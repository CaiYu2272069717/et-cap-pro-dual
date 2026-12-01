#!/usr/bin/env python3
"""Grade raw ET-CAP sessions. Host delivery times are not hardware frame numbers.

Legacy CSVs do not always identify the backend or nominal rate. Metadata wins
over heuristics; use --sequence-authoritative and --expected-fps CHANNEL=FPS
when analyzing an ambiguous legacy session. Clock skews describe delivery,
not sensor exposure synchronization.
"""
from __future__ import annotations

import argparse
from bisect import bisect_right
import csv
import io
from itertools import combinations
import json
import math
import mmap
from pathlib import Path
import re
import struct
import tempfile
import unittest

import cv2
import numpy as np


BASE_COLUMNS = ('frame_index,callback_steady_seconds,wall_time_seconds,uvc_capture_time_seconds,'
                'sequence,sequence_delta,callback_dt_ms,capture_dt_ms,width,height,bytes').split(',')
LITE_COLUMNS = BASE_COLUMNS + ['writer_queue_dropped_total']
CSV_COLUMNS = BASE_COLUMNS + ['offset_bytes', 'flags']
SUFFIX = '_timestamps.csv'
ENTROPY_MARKER = re.compile(rb'\xff+[^\xff\x00\xd0-\xd7]')


def read_xdc_index(xdc_path: Path):
    """Parse XDC1 archive directory -> {entry_name: (offset, size)}."""
    entries = {}
    with xdc_path.open('rb') as f:
        hdr = f.read(48)
        if len(hdr) != 48:
            return entries
        magic, ver, _res, _flags, count, _moff, _msz, dir_off, dir_sz = struct.unpack('<4sHHIIQQQQ', hdr)
        if magic != b'XDC1' or ver != 1:
            return entries
        f.seek(dir_off)
        raw = f.read(dir_sz)
        pos = 0
        for _ in range(count):
            if pos + 32 > len(raw):
                break
            name_len, _mt, _ef, off, sz, _crc, _r2 = struct.unpack_from('<HHIQQII', raw, pos)
            pos += 32
            name = raw[pos:pos + name_len].decode('utf-8', errors='replace')
            pos += name_len
            entries[name] = (off, sz)
    return entries


def read_xdc_entry_text(xdc_path: Path, entries: dict, name: str):
    if name not in entries:
        return None
    off, sz = entries[name]
    with xdc_path.open('rb') as f:
        f.seek(off)
        return f.read(sz).decode('utf-8-sig', errors='replace')


def summarize_data_csv(data_csv_path: Path):
    if not data_csv_path.is_file():
        return None
    scene_frames = pupil_ok = eye3d_ok = gaze_ok = 0
    ages = []
    with data_csv_path.open(encoding='utf-8-sig', newline='') as f:
        reader = csv.DictReader(f)
        for row in reader:
            scene_frames += 1
            if row.get('pupil_detected') == '1':
                pupil_ok += 1
            if row.get('eye_model_valid') == '1':
                eye3d_ok += 1
            if row.get('mapped_gaze_valid') == '1':
                gaze_ok += 1
            age_s = row.get('gaze_age_ms', '')
            if age_s:
                try:
                    v = float(age_s)
                    if math.isfinite(v):
                        ages.append(v)
                except ValueError:
                    pass
    if scene_frames == 0:
        return None
    ages.sort()
    return dict(
        scene_frames=scene_frames,
        pupil_detected_frames=pupil_ok,
        pupil_detected_ratio=pupil_ok / scene_frames,
        eye_model_valid_frames=eye3d_ok,
        eye_model_valid_ratio=eye3d_ok / scene_frames,
        mapped_gaze_valid_frames=gaze_ok,
        mapped_gaze_valid_ratio=gaze_ok / scene_frames,
        gaze_age_p50_ms=ages[len(ages) // 2] if ages else None,
        gaze_age_p95_ms=ages[min(len(ages) - 1, int(len(ages) * 0.95))] if ages else None,
    )


def jpeg_spans(data):
    """Walk concatenated JPEGs independently of CSV lengths. Skip APP thumbnails,
    stuffed entropy bytes and restart markers; also handle multiple scans."""
    pos, size = 0, len(data)
    while pos < size:
        start = pos
        if data[pos:pos+2] != b'\xff\xd8':
            raise ValueError(f'missing SOI at {pos}')
        pos += 2
        while pos < size:
            if data[pos] != 255:
                raise ValueError(f'expected JPEG marker at {pos}')
            while pos < size and data[pos] == 255:
                pos += 1
            if pos == size:
                break
            marker = data[pos]
            pos += 1
            if marker == 0xd9:
                yield start, pos - start
                break
            if marker in (0, 0xd8):
                raise ValueError(f'unexpected marker at {pos-2}')
            if marker == 1 or 0xd0 <= marker <= 0xd7:
                continue
            length = int.from_bytes(data[pos:pos+2], 'big')
            if length < 2 or pos + length > size:
                raise ValueError('invalid JPEG segment length')
            pos += length
            if marker == 0xda:
                match = ENTROPY_MARKER.search(data, pos)
                if match is None:
                    raise ValueError('truncated scan')
                pos = match.start()
        else:
            raise ValueError('truncated JPEG')
        if data[pos-2:pos] != b'\xff\xd9':
            raise ValueError('missing EOI')


def window_fps(times):
    """Count frames in (t-1, t] at 250 ms hops; exclude partial windows."""
    if len(times) < 2 or times[-1] - times[0] < 1:
        return []
    first, last = times[0]+1, times[-1]
    ends = [first + i/4 for i in range(math.floor((last-first)*4)+1)]
    if last - ends[-1] > 1e-6:
        ends.append(last)
    return [bisect_right(times, t) - bisect_right(times, t-1) for t in ends]


def mode(meta, info, override, has_uvc_time):
    if override is not None:
        return override, 'override'
    for source in (info, meta):
        value = source.get('sequence_authoritative')
        if isinstance(value, bool):
            return value, 'metadata'
        backend = str(source.get('backend', '')).lower()
        if 'libuvc' in backend:
            return True, 'metadata'
        if any(s in backend for s in ('directshow', 'dshow', 'ffmpeg')):
            return False, 'metadata'
    return has_uvc_time, 'inferred from UVC capture timestamps (override if unknown)'


def nominal_rate(root, name, meta, info, override, width, observed):
    if override is not None:
        return override, 'override'
    if 'expected_fps' in info:
        return float(info['expected_fps']), 'metadata'
    label = f"{root.name} {meta.get('kit', '')}".lower()
    if 'scene' in name.lower() or width >= 1280:
        return 30., 'legacy scene default'
    if width == 320:
        return 120., 'legacy 320px eye default'
    if 'pro' in label or 'lite' in label:
        return (30. if 'lite' in label else 240.), 'legacy kit name'
    return (240. if observed >= 60 else 30.), 'ambiguous legacy mode: estimated; use --expected-fps'


def _channel(root, name, meta, info, authoritative, fps_override, xdc_path=None, xdc_entries=None):
    times, sequences, offsets, sizes = [], [], [], []
    byte_sum = overflow = errors = width = 0
    indices_ok, has_uvc = True, False
    raw_dir = root / 'raw'
    csv_path = (raw_dir / (name + SUFFIX)) if (raw_dir / (name + SUFFIX)).is_file() else (root / (name + SUFFIX))
    if csv_path.is_file():
        csv_stream = csv_path.open(encoding='utf-8-sig', newline='')
    elif xdc_path is not None and xdc_entries:
        txt = read_xdc_entry_text(xdc_path, xdc_entries, name + SUFFIX)
        if txt is None:
            raise FileNotFoundError(f'missing {name + SUFFIX} in directory and XDC archive')
        csv_stream = io.StringIO(txt)
    else:
        raise FileNotFoundError(f'missing {csv_path}')
    with csv_stream as f:
        reader = csv.DictReader(f)
        if reader.fieldnames not in (BASE_COLUMNS, LITE_COLUMNS, CSV_COLUMNS):
            raise ValueError(f'invalid timestamp header: {reader.fieldnames}')
        for n, row in enumerate(reader):
            index = int(row['frame_index'])
            if n == 0:
                first_index = index
            indices_ok &= index == first_index+n
            t = float(row['callback_steady_seconds'])
            if not math.isfinite(t):
                raise ValueError(f'nonfinite timestamp on frame {index}')
            times.append(t)
            sequences.append(int(row['sequence']))
            has_uvc |= float(row['uvc_capture_time_seconds']) > 0
            size = int(row['bytes'])
            offsets.append(int(row.get('offset_bytes', byte_sum)))
            sizes.append(size)
            byte_sum += size
            width = int(row['width'])
            flags = int(row.get('flags', 0))
            overflow += bool(flags & 1)
            errors += bool(flags & 2)

    n = len(times)
    actual, aligned, sample_ok, framing_error = 0, True, bool(n), None
    path = (raw_dir / (name + '.mjpeg')) if (raw_dir / (name + '.mjpeg')).is_file() else (root / (name + '.mjpeg'))
    file_bytes = path.stat().st_size
    samples = sorted(set(np.linspace(0, n-1, min(20,n), dtype=int).tolist()))
    if file_bytes:
        with path.open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
            try:
                for offset, size in jpeg_spans(data):
                    aligned &= actual < n and (offset, size) == (offsets[actual], sizes[actual])
                    actual += 1
            except ValueError as exc:
                framing_error = str(exc)
            for i in samples:
                off, size = offsets[i], sizes[i]
                if off < 0 or size < 4 or off+size > file_bytes or data[off:off+2] != b'\xff\xd8' or data[off+size-2:off+size] != b'\xff\xd9':
                    sample_ok = False
                    break
                jpeg = np.frombuffer(data[off:off+size], np.uint8)
                if cv2.imdecode(jpeg, cv2.IMREAD_UNCHANGED) is None:
                    sample_ok = False
                    break
    else:
        sample_ok = False

    intervals = [(b-a)*1000 for a,b in zip(times,times[1:])]
    monotonic = bool(n) and all(d >= 0 for d in intervals)
    coverage = bool(n) and indices_ok and monotonic and actual == n and aligned and not framing_error
    duration = times[-1]-times[0] if n else 0.
    effective = (n-1)/duration if duration > 0 else 0.
    expected, expected_source = nominal_rate(root, name, meta, info, fps_override, width, effective)
    if not math.isfinite(expected) or expected <= 0:
        raise ValueError('expected_fps must be finite and positive')
    seq_mode, source = mode(meta, info, authoritative, has_uvc)
    gaps = []
    if seq_mode:
        for i, (a,b) in enumerate(zip(sequences,sequences[1:]), 1):
            delta = (b-a) & 0xffffffff
            if delta != 1:
                gaps.append(dict(frame_index=first_index+i, previous_sequence=a, sequence=b,
                                 sequence_delta=delta, missing=max(0,delta-1), callback_dt_ms=intervals[i-1]))
    missing = sum(g['missing'] for g in gaps)
    ratio = missing/(n+missing) if seq_mode and n else None
    threshold = 45. if expected >= 60 else 80.
    stalls = sum(d > threshold+1e-7 for d in intervals) if not seq_mode else 0
    windows = window_fps(times) if monotonic else []
    # A flag denotes an overflow episode, not its size. Writer totals include
    # consecutive drops, trailing drops and buffered flush/close failures.
    drops = max(overflow, int(info.get('queue_overflow_drops', 0)))
    write_errors = max(errors, int(info.get('write_errors', 0)))
    integrity = byte_sum == file_bytes
    fail, warn = [], []
    if not integrity: fail.append('write_integrity: CSV byte sum != file bytes')
    if not sample_ok: fail.append('sample_decode_ok: invalid sampled JPEG')
    if not coverage: fail.append('timestamps_100pct_covered: rows do not cover valid timestamped frames')
    if framing_error: fail.append(framing_error)
    if not monotonic: fail.append('monotonic_ok: missing or decreasing timestamps')
    if write_errors: fail.append(f'write_errors={write_errors}: {info.get("write_error_message", "CSV flags")}')
    if effective < .70*expected: fail.append('effective_fps below 70% of nominal')
    elif effective < .90*expected: warn.append('effective_fps below 90% of nominal')
    if ratio is not None and ratio > .15: fail.append('sequence drop_ratio above 15%')
    elif ratio is not None and ratio > .02: warn.append('sequence drop_ratio above 2%')
    if drops: warn.append(f'queue_overflow_drops={drops}')
    if stalls: warn.append(f'long_stall_count={stalls} (>{threshold:g} ms)')
    return dict(grade='FAIL' if fail else 'WARN' if warn else 'PASS', reasons=fail+warn,
                sequence_authoritative=seq_mode, sequence_mode_source=source, csv_rows=n, frames=actual,
                start_steady_seconds=times[0] if n else None, end_steady_seconds=times[-1] if n else None,
                duration_seconds=duration, expected_fps=expected, expected_fps_source=expected_source,
                effective_fps=effective, delivery_ratio=effective/expected, per_sec_fps=windows,
                per_sec_min=min(windows, default=None), per_sec_max=max(windows, default=None),
                stall_thresh_ms=None if seq_mode else threshold, long_stall_count=stalls,
                missing_sequence_frames=missing if seq_mode else None, drop_ratio=ratio, gap_events=gaps,
                overflow_flagged_rows=overflow, queue_overflow_drops=drops, write_errors=write_errors,
                csv_bytes_sum=byte_sum, mjpeg_file_bytes=file_bytes, write_integrity=integrity,
                sample_indices=samples, sample_decode_ok=sample_ok, monotonic_ok=monotonic,
                timestamps_100pct_covered=bool(coverage))


def analyze_session(session_dir, sequence_authoritative=None, output=None, expected_fps=None):
    """Return the report and write it as JSON. expected_fps maps channel names to nominal rates."""
    root = Path(session_dir)
    xdc_path = None
    xdc_entries = {}
    if root.is_file() and root.suffix.lower() == '.xdc':
        xdc_path = root
        root = root.parent
    else:
        xdcs = sorted(root.glob('*.xdc'))
        if xdcs:
            xdc_path = xdcs[0]
    if xdc_path is not None:
        xdc_entries = read_xdc_index(xdc_path)
    meta_path = root/'session_meta.json'
    meta = json.loads(meta_path.read_text(encoding='utf-8-sig')) if meta_path.exists() else {}
    infos = meta.get('channels', {})
    raw_dir = root / 'raw'
    raw_mjpegs = list(raw_dir.glob('*.mjpeg')) if raw_dir.is_dir() else []
    raw_csvs = list(raw_dir.glob('*' + SUFFIX)) if raw_dir.is_dir() else []
    names = ({p.stem for p in root.glob('*.mjpeg')} |
             {p.stem for p in raw_mjpegs} |
             {p.name[:-len(SUFFIX)] for p in root.glob('*'+SUFFIX)} |
             {p.name[:-len(SUFFIX)] for p in raw_csvs} |
             {k[:-len(SUFFIX)] for k in xdc_entries if k.endswith(SUFFIX)} |
             set(infos))
    channels, reasons, spans = {}, [], {}
    for name in sorted(names):
        try:
            c = _channel(root,name,meta,infos.get(name,{}),sequence_authoritative,(expected_fps or {}).get(name),
                         xdc_path=xdc_path, xdc_entries=xdc_entries)
        except (ValueError, OSError, csv.Error, TypeError, cv2.error) as exc:
            c = dict(grade='FAIL', reasons=[str(exc)], timestamps_100pct_covered=False)
        channels[name] = c
        reasons.extend(f'{name}: {r}' for r in c['reasons'])
        if c.get('start_steady_seconds') is not None:
            spans[name] = c['start_steady_seconds'], c['end_steady_seconds']
    common = span = 0.
    if spans and len(spans) == len(channels):
        starts, ends = zip(*spans.values())
        common = max(0., min(ends)-max(starts))
        span = max(ends)-min(starts)
    overlap = common/span if span > 0 else 0.
    pairs = [dict(a=a,b=b,start_skew_ms=(s2-s1)*1000,end_skew_ms=(e2-e1)*1000)
             for (a,(s1,e1)),(b,(s2,e2)) in combinations(spans.items(),2)]
    grade = 'PASS'
    if overlap < .90:
        reasons.append('common overlap below 90% of first-to-last session span')
        grade = 'WARN'
    if not channels: reasons.append('no recorded channels')
    if any(c['grade']=='WARN' for c in channels.values()): grade = 'WARN'
    if not channels or any(c['grade']=='FAIL' for c in channels.values()): grade = 'FAIL'
    report = dict(grade=grade, reasons=reasons, channels=channels, common_overlap_seconds=common,
                  overlap_ratio=overlap, pairwise_offsets=pairs)
    usability = summarize_data_csv(root / 'data.csv')
    if usability is not None:
        report['usability'] = usability
    cal_path = root / 'calibration_report.json'
    if cal_path.is_file():
        try:
            report['calibration'] = json.loads(cal_path.read_text(encoding='utf-8-sig'))
        except (OSError, json.JSONDecodeError):
            pass
    Path(output or root/'quality_report.json').write_text(json.dumps(report, indent=2, allow_nan=False)+'\n', encoding='utf-8')
    return report


class QualityTests(unittest.TestCase):
    def fixture(self, seq=False, skip=0, truncate=False, flagged=False, stall=False):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            jpeg = cv2.imencode('.jpg', np.zeros((16,16), np.uint8))[1].tobytes()
            (root/'Eye.mjpeg').write_bytes((jpeg*481)[:481*len(jpeg)-int(truncate)])
            (root/'session_meta.json').write_text(json.dumps({'channels':{'Eye':{'expected_fps':240}}}))
            t, s = 0., 0
            with (root/('Eye'+SUFFIX)).open('w',newline='') as f:
                writer = csv.writer(f); writer.writerow(BASE_COLUMNS if seq else CSV_COLUMNS)
                for i in range(481):
                    delta = 1+int(bool(skip and i and i%skip==0)); s += delta
                    gap = (1000/240*delta if seq else (0.05,0.05,0.05,0.05,20.5)[i%5])
                    if stall and i==120: gap=120.
                    t += gap/1000
                    row = [i,t,t,t if seq else 0,s,delta,gap,0,16,16,len(jpeg)]
                    writer.writerow(row if seq else row+[i*len(jpeg),int(flagged and i==120)])
            report = analyze_session(root)
            return report['grade'], report['channels']['Eye']

    def test_1_healthy_directshow_bursts(self):
        grade, c = self.fixture(); self.assertEqual(grade,'PASS'); self.assertEqual(c['long_stall_count'],0)
        self.assertGreater(c['per_sec_min'],230); self.assertIsNone(c['missing_sequence_frames'])

    def test_2_exact_libuvc_gaps(self):
        for step, grade in [(10,'WARN'),(4,'FAIL')]:
            g,c = self.fixture(seq=True,skip=step); self.assertEqual(g,grade)
            self.assertEqual(c['missing_sequence_frames'],480//step)
            self.assertAlmostEqual(c['drop_ratio'], (480//step)/(481+480//step))

    def test_3_truncated_mjpeg(self):
        grade,c = self.fixture(truncate=True); self.assertEqual(grade,'FAIL'); self.assertFalse(c['write_integrity'])

    def test_4_overflow_or_stall(self):
        for kw,key in [('flagged','queue_overflow_drops'),('stall','long_stall_count')]:
            grade,c = self.fixture(**{kw:True}); self.assertEqual(grade,'WARN'); self.assertEqual(c[key],1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('session_dir',type=Path,nargs='?')
    parser.add_argument('--sequence-authoritative', choices=('true','false'))
    parser.add_argument('--expected-fps', action='append', default=[], metavar='CHANNEL=FPS')
    parser.add_argument('--output',type=Path)
    parser.add_argument('--run-unit-tests', action='store_true')
    args = parser.parse_args()
    if args.run_unit_tests:
        result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(QualityTests))
        return int(not result.wasSuccessful())
    if not args.session_dir or not args.session_dir.is_dir(): parser.error('session directory required')
    try:
        overrides = {k:float(v) for k,v in (item.rsplit('=',1) for item in args.expected_fps)}
    except ValueError: parser.error('use --expected-fps CHANNEL=FPS')
    seq = None if args.sequence_authoritative is None else args.sequence_authoritative=='true'
    report = analyze_session(args.session_dir, seq, args.output, overrides)
    print(json.dumps({k:v for k,v in report.items() if k != 'channels'}, indent=2))
    return int(report['grade']=='FAIL')


if __name__ == '__main__':
    raise SystemExit(main())

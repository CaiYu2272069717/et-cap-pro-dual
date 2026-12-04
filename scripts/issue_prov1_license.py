#!/usr/bin/env python3
"""Issue an offline RSA-2048 signed license.json for XDCLAB Eye Tracking Pro V1 Special Edition."""

import argparse
import base64
import datetime as dt
import json
import pathlib
import subprocess
import tempfile

PRODUCT_NAME = "XDCLAB Eye Tracking Lite"


def find_openssl() -> str:
    candidates = [
        r"D:\xdclab-env\env\Library\bin\openssl.exe",
        "openssl",
    ]
    for c in candidates:
        if pathlib.Path(c).exists():
            return c
    return "openssl"


def b64url_nopad(text: str) -> str:
    return base64.urlsafe_b64encode(text.encode("utf-8")).decode("ascii").rstrip("=")


def canonical_payload(doc: dict) -> bytes:
    lines = [
        "XDCLAB-OFFLINE-LICENSE-V1",
        f"schema={doc['schema']}",
        f"product_b64={b64url_nopad(doc['product'])}",
        f"license_id_b64={b64url_nopad(doc['license_id'])}",
        f"customer_b64={b64url_nopad(doc['customer'])}",
        f"issued_at_utc={doc['issued_at_utc']}",
        f"not_before_utc={doc['not_before_utc']}",
        f"expires_at_utc={doc['expires_at_utc']}",
        f"machine_code_b64={b64url_nopad(doc['machine_code'])}",
    ]
    return ("\n".join(lines) + "\n").encode("utf-8")


def sign_payload(openssl: str, private_key: pathlib.Path, payload: bytes) -> str:
    with tempfile.TemporaryDirectory() as td:
        in_path = pathlib.Path(td) / "payload.txt"
        sig_path = pathlib.Path(td) / "sig.bin"
        in_path.write_bytes(payload)
        subprocess.run(
            [openssl, "dgst", "-sha256", "-sign", str(private_key), "-out", str(sig_path), str(in_path)],
            check=True,
        )
        return base64.b64encode(sig_path.read_bytes()).decode("ascii")


def main() -> None:
    parser = argparse.ArgumentParser(description="Sign a Pro V1 Special Edition license.json")
    parser.add_argument("--key", required=True, help="Path to RSA-2048 private key PEM")
    parser.add_argument("--out", required=True, help="Output license.json path")
    parser.add_argument("--days", type=int, default=7, help="Validity duration in days (default: 7)")
    parser.add_argument("--customer", default="ProV1-Client-Trial", help="Customer label")
    parser.add_argument("--license-id", default="", help="License ID (auto-generated if omitted)")
    parser.add_argument("--machine-code", default="", help="Optional machine code (empty = machine-agnostic)")
    parser.add_argument("--start-utc", default="", help="Optional start UTC (YYYY-MM-DDTHH:MM:SSZ)")
    args = parser.parse_args()

    openssl = find_openssl()
    if args.start_utc:
        start = dt.datetime.strptime(args.start_utc, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=dt.timezone.utc)
    else:
        now = dt.datetime.now(dt.timezone.utc).replace(microsecond=0)
        start = now - dt.timedelta(minutes=5)
    expires = start + dt.timedelta(days=args.days)

    fmt = lambda t: t.strftime("%Y-%m-%dT%H:%M:%SZ")
    license_id = args.license_id or f"PROV1-{start.strftime('%Y%m%d')}-{args.days}D"
    doc = {
        "schema": 1,
        "product": PRODUCT_NAME,
        "license_id": license_id,
        "customer": args.customer,
        "issued_at_utc": fmt(start),
        "not_before_utc": fmt(start),
        "expires_at_utc": fmt(expires),
        "machine_code": args.machine_code,
    }
    payload = canonical_payload(doc)
    doc["signature"] = sign_payload(openssl, pathlib.Path(args.key), payload)

    out_path = pathlib.Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"Issued {out_path}: {license_id} | {doc['not_before_utc']} -> {doc['expires_at_utc']}")


if __name__ == "__main__":
    main()

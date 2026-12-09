#pragma once
#include "camera_driver_policy.h"
#include <cstdint>
#include <string>
#include <vector>

namespace etcap::native_recovery {
enum class NodeKind { Unsupported, Composite, Video };
enum class Outcome : unsigned { Rebound, AlreadyNative, NeedsRestart, NoCompatibleDriver, DeviceChanged, Failed, NotAttempted };
struct Identity { int vid = 0; int pid = 0; bool interfaceNode = false; };
inline std::wstring upper(std::wstring value) {
  for (auto &c : value) if (c >= L'a' && c <= L'z') c -= L'a' - L'A';
  return value;
}
inline bool hex(std::wstring_view text, int &value) {
  value = 0;
  for (auto c : text) {
    int digit = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1;
    if (digit < 0) return false;
    value = value * 16 + digit;
  }
  return !text.empty();
}
inline bool parseIdentity(const std::wstring &literal, Identity &id) {
  id = {};
  if (literal.size() < 23 || literal.size() > 200) return false;
  const auto text = upper(literal);
  if (text.compare(0, 8, L"USB\\VID_") || text.compare(12, 5, L"&PID_")) return false;
  if (!hex(std::wstring_view(text).substr(8, 4), id.vid) || !hex(std::wstring_view(text).substr(17, 4), id.pid) ||
      !cameraDriverPackageFor(id.vid, id.pid)) return false;
  std::size_t offset = 21;
  int ignored;
  if (text.compare(offset, 5, L"&REV_") == 0) {
    if (text.size() < offset + 9 || !hex(std::wstring_view(text).substr(offset + 5, 4), ignored)) return false;
    offset += 9;
  }
  if (text.compare(offset, 4, L"&MI_") == 0) {
    if (text.size() < offset + 6 || !hex(std::wstring_view(text).substr(offset + 4, 2), ignored)) return false;
    id.interfaceNode = true; offset += 6;
  }
  if (offset >= text.size() || text[offset++] != L'\\' || offset == text.size()) return false;
  for (; offset < text.size(); ++offset) {
    const auto c = text[offset];
    if (!((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'&' || c == L'_' || c == L'-' || c == L'.')) return false;
  }
  return true;
}
inline bool legacyService(const std::wstring &value) {
  const auto s = upper(value);
  return s == L"WINUSB" || s == L"LIBUSBK" || s == L"LIBUSB0";
}
inline bool videoCompatibleId(const std::wstring &value) {
  const auto s = upper(value);
  if (s == L"USB\\CLASS_0E") return true;
  if (s.size() != 24 && s.size() != 32) return false;
  int ignored;
  return s.compare(0, 22, L"USB\\CLASS_0E&SUBCLASS_") == 0 &&
         hex(std::wstring_view(s).substr(22, 2), ignored) &&
         (s.size() == 24 || (s.compare(24, 6, L"&PROT_") == 0 && hex(std::wstring_view(s).substr(30, 2), ignored)));
}
inline NodeKind nodeKind(const Identity &id, const std::vector<std::wstring> &compatible) {
  for (const auto &s : compatible) if (upper(s) == L"USB\\COMPOSITE") return id.interfaceNode ? NodeKind::Unsupported : NodeKind::Composite;
  for (const auto &s : compatible) if (videoCompatibleId(s)) return NodeKind::Video;
  return NodeKind::Unsupported;
}
inline bool eligible(const std::wstring &instance, const std::wstring &service, bool present, const std::vector<std::wstring> &compatible) {
  Identity id;
  return present && parseIdentity(instance, id) && legacyService(service) && nodeKind(id, compatible) != NodeKind::Unsupported;
}
inline bool parseRequest(const std::vector<std::wstring> &args, std::vector<std::wstring> &targets) {
  targets.clear();
  if (args.size() < 2 || args.size() > 9 || args[0] != L"--restore") return false;
  for (std::size_t n = 1; n < args.size(); ++n) {
    Identity id;
    if (!parseIdentity(args[n], id)) { targets.clear(); return false; }
    for (const auto &prior : targets) if (upper(prior) == upper(args[n])) { targets.clear(); return false; }
    targets.push_back(args[n]);
  }
  return true;
}
inline std::uint32_t encode(const std::vector<Outcome> &values) {
  if (values.empty() || values.size() > 8) return 0;
  std::uint32_t result = 0xa0000000u | (static_cast<std::uint32_t>(values.size()) << 24);
  for (std::size_t n = 0; n < values.size(); ++n) {
    if (static_cast<unsigned>(values[n]) > 6) return 0;
    result |= static_cast<std::uint32_t>(values[n]) << (3 * n);
  }
  return result;
}
inline bool decode(std::uint32_t code, std::size_t count, std::vector<Outcome> &values) {
  values.clear();
  if (!count || count > 8 || (code & 0xff000000u) != (0xa0000000u | (count << 24))) return false;
  const auto payload = code & 0xffffffu;
  if (count < 8 && (payload >> (count * 3))) return false;
  for (std::size_t n = 0; n < count; ++n) {
    const auto v = (payload >> (n * 3)) & 7;
    if (v > 6) { values.clear(); return false; }
    values.push_back(static_cast<Outcome>(v));
  }
  return true;
}
}

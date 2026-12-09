#include "native_camera_recovery_policy.h"
#include <iostream>
using namespace etcap::native_recovery;
int main() {
  int failures = 0;
  auto check = [&](bool pass, const char *name) { if (!pass) { std::cerr << "FAIL: " << name << '\n'; ++failures; } };
  const std::wstring parent = L"USB\\VID_10BB&PID_2B08\\6&123&0&2";
  const std::wstring eye = L"USB\\VID_0BDE&PID_8076&MI_00\\7&123&0&0000";
  Identity id;
  check(parseIdentity(parent, id) && id.vid == 0x10bb && id.pid == 0x2b08 && !id.interfaceNode, "exact reported parent identity");
  check(parseIdentity(eye, id) && id.interfaceNode, "exact reported interface identity");
  for (auto pair : {L"0EDC&PID_2B10", L"10BB&PID_2B08", L"0C45&PID_6366", L"0BDE&PID_8076"})
    check(parseIdentity(std::wstring(L"USB\\VID_") + pair + L"\\ABC", id), "four allowlisted pairs");
  for (auto bad : {L"ROOT\\USB\\VID_10BB&PID_2B08\\X", L"USB\\VID_10BB&PID_2B080\\X", L"USB\\VID_0BDE&PID_B740\\X", L"USB\\VID_10BB&PID_2B08", L"USB\\VID_10BB&PID_2B08\\", L"USB\\VID_10BB&PID_2B08\\X\"", L"USB\\VID_10BB&PID_2B08&MI_0\\X", L"USB\\VID_10BB&PID_2B08\\X\\Y", L"USB\\VID_10BB&PID_2B08\\X Y"})
    check(!parseIdentity(bad, id), "reject malformed/unsupported instance");
  for (auto svc : {L"WinUSB", L"libusbK", L"libusb0"}) check(legacyService(svc), "exact legacy service");
  for (auto svc : {L"", L"USBDevice", L"usbvideo", L"usbccgp", L"libusbK-extra", L"WinUSB "}) check(!legacyService(svc), "no class-name or service-prefix authorization");
  parseIdentity(parent, id);
  check(nodeKind(id, {L"USB\\COMPOSITE", L"USB\\Class_0E&SubClass_03&Prot_00"}) == NodeKind::Composite, "composite takes precedence over video class");
  check(nodeKind(id, {}) == NodeKind::Unsupported, "no compatible IDs never inferred from name/class");
  check(nodeKind(id, {L"USB\\Class_0E"}) == NodeKind::Video, "single video device");
  parseIdentity(eye, id);
  check(nodeKind(id, {L"USB\\Class_0E&SubClass_01&Prot_00"}) == NodeKind::Video, "video interface");
  for (auto bad : {L"USB\\Class_0Evil", L"USB\\Class_0E0", L"USB\\Class_0E&Garbage", L"USB\\Class_03", L"USB\\COMPOSITE"})
    check(nodeKind(id, {bad}) == NodeKind::Unsupported, "reject nonvideo or composite interface");
  check(eligible(parent, L"WinUSB", true, {L"USB\\COMPOSITE"}), "present legacy eligible");
  check(!eligible(parent, L"WinUSB", false, {L"USB\\COMPOSITE"}), "absent not eligible");
  check(!eligible(parent, L"usbccgp", true, {L"USB\\COMPOSITE"}), "already native never writable");
  std::vector<std::wstring> targets;
  check(parseRequest({L"--restore", parent, eye}, targets) && targets.size() == 2, "literal ordered CLI");
  for (auto args : std::vector<std::vector<std::wstring>>{{}, {parent}, {L"--restore"}, {L"--restore", parent, upper(parent)}, {L"--restore", parent, L"--force"}, {L"--scan", parent}, {L"--restore", L"USB\\VID_0000&PID_0000\\X"}})
    check(!parseRequest(args, targets), "reject invalid options/duplicates/unsupported CLI");
  std::vector<std::wstring> eight{L"--restore"};
  for (int n = 0; n < 8; ++n) eight.push_back(parent + std::to_wstring(n));
  check(parseRequest(eight, targets) && targets.size() == 8, "eight limit accepted");
  eight.push_back(parent + L"8"); check(!parseRequest(eight, targets), "ninth rejected");
  std::vector<Outcome> values{Outcome::Rebound, Outcome::Failed, Outcome::NeedsRestart, Outcome::NoCompatibleDriver, Outcome::DeviceChanged, Outcome::NotAttempted, Outcome::AlreadyNative, Outcome::Rebound}, decoded;
  check(decode(encode(values), 8, decoded) && decoded == values, "ordered partial failure/restart results");
  for (auto code : {0u, 5u, 0xffffffffu, 0xa1000007u, 0xa1000008u, 0xa2000000u})
    check(!decode(code, 1, decoded), "reject malformed or wrong-count status");
  check(encode({}) == 0, "empty result not marked");
  std::cout << "native recovery policy: " << failures << " failures\n";
  return failures ? 1 : 0;
}

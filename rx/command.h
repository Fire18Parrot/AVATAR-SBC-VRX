// Settings of the VTX, sent inside the beacons (format: AVATAR-OPENRF, docs/PORTING.md, section 6). The VTX keeps them, also without power.
#pragma once
#include "avatar/beacongen.h"
#include "avatar/telemetry.h"
#include <memory>
#include <string>
#include <vector>
namespace avrx {
struct VtxCommand {
  std::vector<std::vector<uint8_t>> elements, packets; std::string reply; int tries = 0; bool done = false;
  static Bytes_ inner(const Bytes_ &d) { Bytes_ p{0xff, 0x5a, 0, 4, 0, 0, uint8_t(d.size()), 0, 0, 0}; unsigned h = 0, s = 0; for (uint8_t b : p) h += b; for (uint8_t b : d) s += b; p.push_back(uint8_t(h)); p.push_back(uint8_t(s)); p.push_back(uint8_t(s >> 8)); p.insert(p.end(), d.begin(), d.end()); return p; }
  static Bytes_ frame(const Bytes_ &body) { Bytes_ u{0xff, 0x5a, 0x0f, uint8_t(body.size()), uint8_t(body.size() >> 8)}; unsigned h = 0, s = 0; for (uint8_t b : u) h += b; for (uint8_t b : body) s += b; u.push_back(uint8_t(h)); u.insert(u.end(), body.begin(), body.end()); u.push_back(uint8_t(s)); u.push_back(uint8_t(s >> 8)); return u; }
  // which 0x35: power, value + 4 = dBm (only 10, 19, 21, 23, 24: the values of the goggles' menu; the VTX does not check). which 0x61: 0 low power until armed, 1 full power at once
  static std::shared_ptr<VtxCommand> make(int which, int value) {
    if (which == 0x35 ? value != 10 && value != 19 && value != 21 && value != 23 && value != 24 : which != 0x61 || (value != 0 && value != 1)) return nullptr;
    auto k = std::make_shared<VtxCommand>(); Bytes_ d{uint8_t(which), uint8_t(value)}; if (which == 0x35) d.push_back(0); Bytes_ body{0x20, 0x0d}; const Bytes_ in = inner(d); body.insert(body.end(), in.begin(), in.end()); k->reply = hexs(inner({uint8_t(which), 0}));
    const Bytes_ u = frame(body); for (size_t i = 0; i < u.size(); i += 10) { const size_t m = std::min<size_t>(10, u.size() - i); std::vector<uint8_t> e{uint8_t(m << 2)}; e.insert(e.end(), u.begin() + long(i), u.begin() + long(i + m)); k->elements.push_back(e); }
    return k; }
  bool build(const BeaconMaker &mk, const BeaconPlan &p) { packets.clear(); for (size_t q = 0; q < elements.size(); q++) { const int at = 256 + int(q); packets.push_back(mk.packet(beacon_message(p, BeaconKind::Connected, at, at - 150, elements[q]))); if (packets.back().empty()) return false; } return true; }
};
} // namespace avrx

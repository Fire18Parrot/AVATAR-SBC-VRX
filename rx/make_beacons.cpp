// mkpkt channel offset_Hz goggles vtx search|connected first count modulation out : count packets of 17813 bytes (no checksum)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "beacongen.h"
int main(int c, char **v) {
  if (c != 10) return 2; avrx::BeaconPlan p; p.channel_mhz = atoi(v[1]); p.beacon_off_hz = atof(v[2]); p.goggles = strtoul(v[3], 0, 16); p.vtx = strtoul(v[4], 0, 16); p.mcs = atoi(v[8]);
  const bool s = !strcmp(v[5], "search"); const int a = atoi(v[6]), n = atoi(v[7]); avrx::BeaconMaker m(p.beacon_off_hz); if (!m.ok()) return 1; FILE *f = fopen(v[9], "wb");
  for (int i = 0; i < n; i++) { auto b = m.packet(avrx::beacon_message(p, s ? avrx::BeaconKind::Search : avrx::BeaconKind::Connected, a + i, s ? 0 : a + i - 150)); if (b.size() != avrx::kBeaconBytes) return 1; fwrite(b.data(), 1, b.size(), f); }
  return fclose(f);
}

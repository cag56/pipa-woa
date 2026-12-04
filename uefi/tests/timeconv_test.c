/* Host test for PipaTimeConv.h: reads unix seconds from stdin, prints Y-M-D h:m:s */
#include <stdio.h>
#include <stdint.h>
typedef uint64_t UINT64; typedef uint16_t UINT16; typedef uint8_t UINT8;
#include "../PipaRtcPkg/PipaRtcTimeDxe/PipaTimeConv.h"
int main(void) {
  unsigned long long u; PIPA_CIVIL_TIME c;
  while (scanf("%llu", &u) == 1) {
    PipaUnixToCivil(u, &c);
    printf("%llu %04u-%02u-%02u %02u:%02u:%02u\n", u, c.Year, c.Month, c.Day, c.Hour, c.Minute, c.Second);
  }
  return 0;
}

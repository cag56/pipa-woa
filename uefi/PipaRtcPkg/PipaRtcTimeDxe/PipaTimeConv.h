/** @file
  Unix seconds -> proleptic Gregorian civil date/time (UTC).
  Pure integer code, no library calls; shared by PipaRtcTimeDxe and the host unit test.
  Algorithm: H. Hinnant, "civil_from_days".

  Copyright (c) 2026 cag56
  SPDX-License-Identifier: MIT
**/

#ifndef PIPA_TIME_CONV_H_
#define PIPA_TIME_CONV_H_

#define PIPA_GPS_EPOCH_UNIX  315964800ULL   // 1980-01-06T00:00:00Z

typedef struct {
  UINT16    Year;
  UINT8     Month;
  UINT8     Day;
  UINT8     Hour;
  UINT8     Minute;
  UINT8     Second;
} PIPA_CIVIL_TIME;

static inline
void
PipaUnixToCivil (
  UINT64           Unix,
  PIPA_CIVIL_TIME  *Out
  )
{
  UINT64  Days;
  UINT64  Rem;
  UINT64  Z;
  UINT64  Era;
  UINT64  Doe;
  UINT64  Yoe;
  UINT64  Y;
  UINT64  Doy;
  UINT64  Mp;
  UINT64  D;
  UINT64  M;

  Days = Unix / 86400ULL;
  Rem  = Unix % 86400ULL;

  Z   = Days + 719468ULL;           // days since 0000-03-01 (Unix >= 0 -> Z >= 0)
  Era = Z / 146097ULL;
  Doe = Z - Era * 146097ULL;                                            // [0, 146096]
  Yoe = (Doe - Doe / 1460ULL + Doe / 36524ULL - Doe / 146096ULL) / 365ULL;  // [0, 399]
  Y   = Yoe + Era * 400ULL;
  Doy = Doe - (365ULL * Yoe + Yoe / 4ULL - Yoe / 100ULL);              // [0, 365]
  Mp  = (5ULL * Doy + 2ULL) / 153ULL;                                   // [0, 11]
  D   = Doy - (153ULL * Mp + 2ULL) / 5ULL + 1ULL;                       // [1, 31]
  M   = (Mp < 10ULL) ? (Mp + 3ULL) : (Mp - 9ULL);                       // [1, 12]
  if (M <= 2ULL) {
    Y++;
  }

  Out->Year   = (UINT16)Y;
  Out->Month  = (UINT8)M;
  Out->Day    = (UINT8)D;
  Out->Hour   = (UINT8)(Rem / 3600ULL);
  Out->Minute = (UINT8)((Rem % 3600ULL) / 60ULL);
  Out->Second = (UINT8)(Rem % 60ULL);
}

#endif

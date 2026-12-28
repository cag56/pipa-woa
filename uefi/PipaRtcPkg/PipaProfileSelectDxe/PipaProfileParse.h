/** @file
  profile.txt parser for PipaProfileSelectDxe. Pure C, no firmware dependencies (host-testable).
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef PIPA_PROFILE_PARSE_H_
#define PIPA_PROFILE_PARSE_H_

#define PIPA_PROFILE_MAX_FILE   256
#define PIPA_PROFILE_D2         0   /* default: nothing installed, = image D2 */
#define PIPA_PROFILE_AUDIO      1   /* SSDT PIPADSP0 (DSPC), = r13a ACPI */
#define PIPA_PROFILE_PIPAAW     2   /* SSDT PIPADSP0 + PIPAAUD0 (DSPC + AMPS), = r13b ACPI */
#define PIPA_PROFILE_INVALID   (-1)

static int PipaProfileLower (unsigned char c) { return (c >= (unsigned char)(0x41) && c <= (unsigned char)(0x5a)) ? (int)(c + 0x20) : (int)c; }

/* name (len bytes, no terminator) against a lower-case ASCII word */
static int PipaProfileNameIs (const unsigned char *s, unsigned long len, const char *w)
{
  unsigned long i;
  for (i = 0; i < len; i++) {
    if (w[i] == 0 || PipaProfileLower (s[i]) != (int)(unsigned char)w[i]) return 0;
  }
  return w[len] == 0;
}

/*
  Returns PIPA_PROFILE_D2/AUDIO/PIPAAW for a valid file, PIPA_PROFILE_INVALID for anything doubtful
  (the caller then uses the default d2). Rules: size 1..256; ASCII only (no BOM, no NUL, no bytes >= 0x80);
  lines end in LF or CRLF; empty lines and lines starting with # ignored; exactly one line "profile=<name>"
  (trailing spaces/tabs tolerated); any other line, a second profile=, an unknown name -> INVALID.
*/
static int PipaProfileParse (const unsigned char *b, unsigned long n)
{
  unsigned long i, s, e;
  int found = 0, prof = PIPA_PROFILE_INVALID;

  if (b == 0 || n == 0 || n > PIPA_PROFILE_MAX_FILE) return PIPA_PROFILE_INVALID;
  for (i = 0; i < n; i++) {
    if (b[i] == 0 || b[i] >= 0x80) return PIPA_PROFILE_INVALID;
    if (b[i] == 0x0d && !(i + 1 < n && b[i + 1] == 0x0a)) return PIPA_PROFILE_INVALID;  /* bare CR */
  }
  s = 0;
  while (s < n) {
    e = s;
    while (e < n && b[e] != 0x0a) e++;
    {
      unsigned long le = e;                      /* line end (exclusive) */
      if (le > s && b[le - 1] == 0x0d) le--;     /* CRLF */
      while (le > s && (b[le - 1] == 0x20 || b[le - 1] == 0x09)) le--;
      if (le > s && b[s] != 0x23) {              /* not empty, not a comment */
        if (le - s > 8 && PipaProfileNameIs (b + s, 8, "profile=") ) {
          int p;
          if (found) return PIPA_PROFILE_INVALID;
          found = 1;
          if (PipaProfileNameIs (b + s + 8, le - s - 8, "d2")) p = PIPA_PROFILE_D2;
          else if (PipaProfileNameIs (b + s + 8, le - s - 8, "audio")) p = PIPA_PROFILE_AUDIO;
          else if (PipaProfileNameIs (b + s + 8, le - s - 8, "pipaaw")) p = PIPA_PROFILE_PIPAAW;
          else return PIPA_PROFILE_INVALID;
          prof = p;
        } else {
          return PIPA_PROFILE_INVALID;
        }
      }
    }
    s = e + 1;
  }
  return found ? prof : PIPA_PROFILE_INVALID;
}
#endif

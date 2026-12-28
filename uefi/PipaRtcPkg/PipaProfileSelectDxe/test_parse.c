/* host test of PipaProfileParse.h: gcc -Wall -Werror -o t test_parse.c && ./t */
#include <stdio.h>
#include <string.h>
#include "PipaProfileParse.h"
static int fails;
static void T(const char *name, const char *s, unsigned long n, int want)
{
  int g = PipaProfileParse((const unsigned char *)s, n);
  if (g != want) { printf("FAIL %s: got %d want %d\n", name, g, want); fails++; } else printf("ok   %s\n", name);
}
#define S(name, str, want) T(name, str, sizeof(str) - 1, want)
int main(void)
{
  char big[400];
  S("d2", "profile=d2\n", PIPA_PROFILE_D2);
  S("audio", "profile=audio\n", PIPA_PROFILE_AUDIO);
  S("pipaaw", "profile=pipaaw\n", PIPA_PROFILE_PIPAAW);
  S("no-newline", "profile=audio", PIPA_PROFILE_AUDIO);
  S("CRLF", "profile=audio\r\n", PIPA_PROFILE_AUDIO);
  S("CRLF+comment", "# hi\r\n\r\nprofile=PipaAW\r\n", PIPA_PROFILE_PIPAAW);
  S("trailing-space", "profile=audio  \n", PIPA_PROFILE_AUDIO);
  S("blank+comment", "\n# x\n\nprofile=d2\n# y\n", PIPA_PROFILE_D2);
  S("two-profile", "profile=audio\nprofile=d2\n", PIPA_PROFILE_INVALID);
  S("unknown-name", "profile=sensors\n", PIPA_PROFILE_INVALID);
  S("r13-not-v1", "profile=r13\n", PIPA_PROFILE_INVALID);
  S("empty-name", "profile=\n", PIPA_PROFILE_INVALID);
  S("extra-key", "profile=audio\nfoo=1\n", PIPA_PROFILE_INVALID);
  S("space-in-name", "profile=au dio\n", PIPA_PROFILE_INVALID);
  S("prefix-only", "profile=audi\n", PIPA_PROFILE_INVALID);
  S("longer-name", "profile=audiox\n", PIPA_PROFILE_INVALID);
  S("leading-space", " profile=audio\n", PIPA_PROFILE_INVALID);
  S("no-profile", "# only comment\n", PIPA_PROFILE_INVALID);
  S("BOM", "\xef\xbb\xbfprofile=audio\n", PIPA_PROFILE_INVALID);
  S("non-ascii", "profile=audio\n# \xd0\x96\n", PIPA_PROFILE_INVALID);
  S("NUL", "profile=audio\n\0#", PIPA_PROFILE_INVALID);
  S("bare-CR", "profile=audio\r", PIPA_PROFILE_INVALID);
  T("empty", "", 0, PIPA_PROFILE_INVALID);
  T("null", 0, 5, PIPA_PROFILE_INVALID);
  memset(big, '#', sizeof(big)); memcpy(big, "profile=audio\n", 14); big[255] = '\n';
  T("256-bytes-ok", big, 256, PIPA_PROFILE_AUDIO);
  T("257-bytes", big, 257, PIPA_PROFILE_INVALID);
  S("key-upper", "PROFILE=AUDIO\n", PIPA_PROFILE_AUDIO);
  printf(fails ? "FAILED %d\n" : "ALL PASS\n", fails);
  return fails != 0;
}

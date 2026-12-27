// What `newlocale`, `setmntent` and `fts_open` return is owned as a stream is
// (RFC 0043, amendment 179).
// RUN: %weavec_cc -std=gnu17 -D_GNU_SOURCE -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <langinfo.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fts.h>
#include <weavec.h>
#if __has_include(<xlocale.h>)
#include <xlocale.h>
#endif

int isUtf8(void) {
  locale_t locale = newlocale(LC_CTYPE_MASK, "", (locale_t)0);
  if (!locale)
    return 0;
  int is = strcmp(nl_langinfo_l(CODESET, locale), "UTF-8") == 0;
  freelocale(locale);
  return is;
}

int kept(void) {
  locale_t locale = newlocale(LC_CTYPE_MASK, "", (locale_t)0);
  if (!locale)
    return 0;
  return strcmp(nl_langinfo_l(CODESET, locale), "UTF-8") == 0; // expected-error {{returning while 'locale' may still own its block [weavec-safe:owner-leak]}}
}

int twice(void) {
  locale_t locale = newlocale(LC_CTYPE_MASK, "", (locale_t)0);
  if (!locale)
    return 0;
  freelocale(locale);
  freelocale(locale); // expected-error {{'locale' is used after it was released by 'freelocale' [weavec-safe:owner-moved]}}
  return 1;
}

int files(char *const *paths) {
  FTS *tree = fts_open(paths, FTS_PHYSICAL, NULL);
  if (!tree)
    return -1;
  int n = 0;
  while (fts_read(tree))
    n++;
  fts_close(tree);
  return n;
}

#if __has_include(<mntent.h>)
#include <mntent.h>
int mounts(void) {
  FILE *table = setmntent("/proc/mounts", "r");
  if (!table)
    return -1;
  int n = 0;
  while (getmntent(table))
    n++;
  endmntent(table);
  return n;
}
#endif

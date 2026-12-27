// A `std::unique_ptr` whose deleter calls `freelocale` holds what `newlocale`
// returned (RFC 0043, amendment 179).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <clocale>
#include <langinfo.h>
#include <locale.h>
#include <memory>
#include <string>
#if __has_include(<xlocale.h>)
#include <xlocale.h>
#endif

struct FreeLocale {
  using pointer = locale_t;
  void operator()(locale_t locale) const { freelocale(locale); }
};
using Locale = std::unique_ptr<locale_t, FreeLocale>;

std::string encoding() {
  Locale locale(newlocale(LC_CTYPE_MASK, "", nullptr));
  return locale ? nl_langinfo_l(CODESET, locale.get()) : "";
}
std::string encodingNow() { return nl_langinfo(CODESET); }

Locale changed(Locale base) {
  return Locale(newlocale(LC_TIME_MASK, "C", base.release())); // expected-error {{'newlocale' releases a block by hand [weavec-safe:raw-owner]}} expected-error {{'release' takes a block away from the object that owns it [weavec-safe:raw-owner]}} expected-error {{the value holds a borrow of 'base' and is returned [weavec-safe:escape]}}
}

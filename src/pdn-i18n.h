/*
 * pdn-i18n.h - message translation with GNU gettext.
 *
 * Translation domain: "pdn-pixbuf". Translation files: <LOCALEDIR>/<language>/LC_MESSAGES/pdn-pixbuf.mo
 * The source strings (msgid) are in English: if there is no translation for the user's language,
 * they see the English text. How to add a language is described in po/README.md.
 *
 * Building without translations (e.g. musl without libintl): -DPDN_DISABLE_NLS
 *
 * SPDX-License-Identifier: Zlib
 */
#ifndef PDN_I18N_H
#define PDN_I18N_H

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "pdn-pixbuf"
#endif
#ifndef PDN_LOCALEDIR
#define PDN_LOCALEDIR "/usr/share/locale"
#endif

#ifdef __cplusplus
extern "C" {
#endif
/* Translate a string in the pdn-pixbuf domain (the translation directory is bound once).
 * format_arg: the compiler checks the arguments of _("... %s ...") passed to printf-like
 * functions against the English format string, exactly as for an untranslated literal. */
#if defined(__GNUC__)
__attribute__((format_arg(1)))
#endif
const char *pdn_gettext(const char *msgid);
#ifdef __cplusplus
}
#endif

#define _(s)  pdn_gettext(s)
#define N_(s) (s)

#endif

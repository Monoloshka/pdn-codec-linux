/*
 * pdn-i18n.h - перевод сообщений через GNU gettext.
 *
 * Домен перевода: "pdn-codec". Файлы переводов: <LOCALEDIR>/<язык>/LC_MESSAGES/pdn-codec.mo
 * Исходные строки (msgid) написаны по-английски: если перевода на язык пользователя нет,
 * он увидит английский текст. Как добавить язык, описано в po/README.md.
 *
 * Сборка без перевода (например, musl без libintl): -DPDN_DISABLE_NLS
 *
 * SPDX-License-Identifier: Zlib
 */
#ifndef PDN_I18N_H
#define PDN_I18N_H

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "pdn-codec"
#endif
#ifndef PDN_LOCALEDIR
#define PDN_LOCALEDIR "/usr/share/locale"
#endif

#ifdef __cplusplus
extern "C" {
#endif
/* Перевести строку в домене pdn-codec (каталог перевода привязывается один раз). */
const char *pdn_gettext(const char *msgid);
#ifdef __cplusplus
}
#endif

#define _(s)  pdn_gettext(s)
#define N_(s) (s)

#endif

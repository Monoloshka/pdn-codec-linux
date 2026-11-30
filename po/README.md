# pdn-pixbuf Translations

All human-readable text is translated using **GNU gettext**, the standard Linux translation system.

What is translated:

| Where visible | Where from |
|---|---|
| "Type: Paint.NET Image" in the file manager, file properties, "Open with" | MIME type description (`data/paintnet.xml.in`) |
| error message in Xviewer, Eye of GNOME, etc. ("Paint.NET: File truncated") | gdk-pixbuf module, decoder core |
| `pdn2png`, `png2pdn`, `pdn-thumbnailer --help` | utility |
| `install.sh`, `uninstall.sh` | installation scripts |

The source strings (msgid) are written in English. If there is no translation for the user's language, they will
see the English text.

Currently, the following translations are available: `af` (Afrikaans), `ar` (Arabic), `de` (German), `es` (Spanish),
`hi` (Hindi), `ja` (Japanese), `ru` (Russian), `sw` (Swahili). The language is selected automatically based on the system settings (`LANGUAGE`, `LC_ALL`, `LC_MESSAGES`, `LANG`); you don't need to enable anything else.
Translations other than Russian are done using a neural network: if you are a native speaker and notice an inaccuracy,
correct `po/KOD.po`.

## How to add a language

1. Find the language code (see below), for example, `uk` for Ukrainian.
2. Create a translation file from the template:
```sh
make pot # update template po/pdn-pixbuf.pot
msginit -l uk_UA.UTF-8 -i po/pdn-pixbuf.pot -o po/uk.po
```
`msginit` will automatically insert the pluralization rule (`Plural-Forms`) for the language. If it
set `charset=ASCII`, change it to `charset=UTF-8`.
3. Translate `po/uk.po` in any editor (Poedit, Lokalize, GTranslator, or a plain text editor).
4. Add the code to `po/LINGUAS` (one per line).
5. Check and build:
```sh
msgfmt --check --statistics -o /dev/null po/uk.po
make
```
6. View the result without changing the system language:
```sh
LANGUAGE=uk build/pdn-thumbnailer --help # after installation (make install)
```

When new lines appear in the program: `make update-po` merges them into all `po/*.po`.
New entries are marked `fuzzy` or left empty; they need to be translated.

### Rules

* `%s`, `%d`, `%u`, `%lld` must be preserved: the same number and of the same type. The order can be changed
only with numbers: `%2$s ... %1$s` (then numbers are needed for everyone).
* `$arg`, `$t`, `$log` in script lines are variable names; do not translate them.
* `\n` at the end of a line, keep it if it was present in the original.
* The `#.TRANSLATORS:` comments in `.po` explain what will be substituted for `%s`.

## What standard should the translation file be named according to?

The filename is the **POSIX locale name** without the encoding: `language[_COUNTRY][@variant]`.

| Part | Standard | Example |
|---|---|---|
| language | **ISO 639-1** (two letters), if the language has one; otherwise **ISO 639-2/639-3** (three letters) | `ru`, `kk`, `uk`; `ast` (Asturian), `fil` (Filipino) |
| Country (optional) | **ISO 3166-1 alpha-2**; only if the language variant is country-specific | `pt_BR`, `en_GB`, `zh_CN`, `zh_TW` |
| Variant (optional) | POSIX modifier after `@`, most often the script | `sr@latin`, `uz@cyrillic`, `be@latin`, `ca@valencia` |

This is **not** the BCP 47 format from the web: it is written `pt_BR`, not `pt-BR`; `sr@latin`, not `sr-Latn`.

Full lists: `/usr/share/iso-codes/json/iso_639-*.json` (`iso-codes` package) and the list of locales
of your system `/usr/share/i18n/SUPPORTED` (Debian/Ubuntu/Mint) or `locale -a` (installed).

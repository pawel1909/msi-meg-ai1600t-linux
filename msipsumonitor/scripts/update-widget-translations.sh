#!/bin/sh
# Updates the translations of the Plasma widget.
#   1. xgettext: i18n() texts from QML -> translations/<id>.pot
#   2. msgmerge: new texts into translations/pl.po (to be translated by hand)
#   3. msgfmt:   pl.po -> contents/locale/pl/LC_MESSAGES/plasma_applet_<id>.mo
# Plasma looks for widget translations in contents/locale of the package; the
# domain is "plasma_applet_<Id from metadata.json>".
# Requires: gettext (xgettext, msgmerge, msgfmt).
#   sh msipsumonitor/scripts/update-widget-translations.sh [--check]
# --check: writes nothing, fails when .pot/.mo are out of date
# or pl.po has untranslated or fuzzy entries.

set -eu

widget_id="io.github.pawel.msipsumonitor.power"
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
plasma_dir="$script_dir/../packaging/plasma"
package_dir="$plasma_dir/$widget_id"
tr_dir="$plasma_dir/translations"
pot="$tr_dir/$widget_id.pot"
mo_dir="$package_dir/contents/locale/pl/LC_MESSAGES"
mo="$mo_dir/plasma_applet_$widget_id.mo"
check=0
[ "${1:-}" = "--check" ] && check=1

for tool in xgettext msgmerge msgfmt; do
    command -v "$tool" >/dev/null 2>&1 || {
        printf 'Error: %s missing (package gettext).\n' "$tool" >&2
        exit 1
    }
done

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

(
    cd "$package_dir/contents/ui"
    xgettext --from-code=UTF-8 -L JavaScript --no-wrap --sort-by-file \
        -ki18n:1 -ki18np:1,2 -ki18nc:1c,2 -ki18ncp:1c,2,3 \
        --package-name="$widget_id" \
        -o "$tmp/raw.pot" \
        main.qml CompactRepresentation.qml FullRepresentation.qml \
        configGeneral.qml ../config/config.qml
)
# Constant header (no date), so that --check can compare the files byte for byte.
sed -e '/^"POT-Creation-Date:/d' -e 's/charset=CHARSET/charset=UTF-8/' \
    "$tmp/raw.pot" > "$tmp/new.pot"

msgmerge --quiet --no-wrap --no-fuzzy-matching -o "$tmp/pl.po" "$tr_dir/pl.po" "$tmp/new.pot"
msgfmt --check -o "$tmp/pl.mo" "$tmp/pl.po"

stats=$(msgfmt --statistics -o /dev/null "$tmp/pl.po" 2>&1)
printf 'pl: %s\n' "$stats"

if [ "$check" -eq 1 ]; then
    rc=0
    cmp -s "$tmp/new.pot" "$pot" || { echo 'NIEAKTUALNE: szablon .pot' >&2; rc=1; }
    cmp -s "$tmp/pl.mo" "$mo" || { echo 'OUT OF DATE: .mo file' >&2; rc=1; }
    case "$stats" in
        *untranslated*|*fuzzy*) echo 'INCOMPLETE: pl.po has untranslated/fuzzy entries' >&2; rc=1 ;;
    esac
    exit "$rc"
fi

mkdir -p "$mo_dir"
cp "$tmp/new.pot" "$pot"
cp "$tmp/pl.po" "$tr_dir/pl.po"
cp "$tmp/pl.mo" "$mo"
printf 'Written: %s\n' "$pot" "$tr_dir/pl.po" "$mo"

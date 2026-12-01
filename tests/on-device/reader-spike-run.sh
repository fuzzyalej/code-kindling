#!/bin/sh
# reader-spike-run.sh — kindling-reader Task 1, Step 6 measurement matrix.
#
# Run ON the Kindle from the spike directory, with the launcher stopped:
#   sv down kindling-launcher
#   cd /mnt/storage/kindling/spike && sh ./reader-spike-run.sh
#   sv up kindling-launcher
#
# Expects in the current directory: reader-spike-bundled and/or
# reader-spike, fonts/ (Literata-*.ttf, Inter-*.ttf), fontface-justify.css,
# fontface-ragged.css, justify-hyphens.css, ragged.css and the books
# (*.epub, *.pdf, *.cbz; override with BOOKS="a.epub b.pdf"). The
# fontface-*.css files load the fonts from the absolute path
# /mnt/storage/kindling/spike/fonts, so run it from that directory.
#
# Binaries: reader-spike-bundled is static, on MuPDF 1.22 with its bundled
# third-party libs (renders EPUB text correctly); reader-spike uses the
# rootfs /usr/lib/libmupdf.so (Buildroot, system harfbuzz/freetype: EPUB
# text is invisible and pagination ~4.5x too long). SPIKE= picks the main
# one (default: reader-spike-bundled if present).
#
# Matrix per reflowable book (*.epub): --mode gl16/reagl x --size 36/52 x
# --css fontface-justify/fontface-ragged, plus controls at gl16/36 with
# justify-hyphens.css/ragged.css (font-family only, no @font-face). All with
# --show --font-dir fonts. Fixed-layout books (*.pdf, *.cbz): gl16/reagl
# at size 36, no css. Then, for the long novel (LONG_BOOK, default
# war-and-peace.epub): one --store-mb 24 run (gl16, 36, fontface-justify)
# and, if both binaries exist, one run of ./reader-spike as a control.
#
# Start position per book: START_<name> with non-alphanumerics as "_",
# e.g. START_war_and_peace="--start-chapter 3 --start-page 1" (default:
# chapter 3 = "CHAPTER II" prose; page 0 of every Gutenberg chapter is
# blank because of div.chapter { page-break-before: always }).
#
# Between --show runs: PAUSE=1 waits for Enter (look at the panel);
# otherwise sleep 3. All output goes to results.txt (previous one kept as
# results.txt.prev); PGMs of the first 3 pages of each run go to pgm/RUN/.
# busybox 1.28 ash compatible.

if [ -z "$SPIKE" ]; then
    if [ -x ./reader-spike-bundled ]; then
        SPIKE=./reader-spike-bundled
    else
        SPIKE=./reader-spike
    fi
fi
OUT=results.txt
START_war_and_peace=${START_war_and_peace:---start-chapter 3 --start-page 1}
LONG_BOOK=${LONG_BOOK:-war-and-peace.epub}
PAUSE=${PAUSE:-0}
TURNS=${TURNS:-20}

if [ ! -x "$SPIKE" ]; then
    echo "reader-spike-run: $SPIKE not found or not executable (cd to the spike dir)" >&2
    exit 1
fi
if [ ! -d fonts ]; then
    echo "reader-spike-run: fonts/ missing" >&2
    exit 1
fi
if [ -z "$BOOKS" ]; then
    BOOKS=$(ls *.epub *.pdf *.cbz 2>/dev/null)
fi
if [ -z "$BOOKS" ]; then
    echo "reader-spike-run: no books found" >&2
    exit 1
fi

[ -f "$OUT" ] && mv -f "$OUT" "$OUT.prev"
: > "$OUT"
mkdir -p pgm

RUN=0

# start_for BOOKNAME: the --start-chapter/--start-page args for a book
start_for() {
    v=$(echo "$1" | tr -c 'A-Za-z0-9\n' '_')
    eval "echo \"\${START_$v:-}\""
}

# run [-b BINARY] TAG ARGS... : one spike invocation, header + output to $OUT
run() {
    bin=$SPIKE
    if [ "$1" = -b ]; then
        bin=$2
        shift 2
    fi
    tag=$1
    shift
    RUN=$((RUN + 1))
    dir=pgm/$(printf '%03d' $RUN)-$tag
    mkdir -p "$dir"
    {
        echo "=== run=$RUN tag=$tag bin=$bin date=$(date '+%Y-%m-%d %H:%M:%S') args=$* ==="
    } >> "$OUT"
    echo "[$RUN] $tag: $*"
    "$bin" --turns "$TURNS" --pgm "$dir" "$@" > "$dir/out.txt" 2>&1
    echo "exit=$?" >> "$dir/out.txt"
    cat "$dir/out.txt" >> "$OUT"
    echo >> "$OUT"
    grep -E '^(error|exit|open_ms|first_page_ms|page_fonts|turn_ms_median|refresh_submit_ms_median|refresh_ms_median|chapter_layout_ms_max|total_pages|vmhwm_kb)=' \
        "$dir/out.txt" | tr '\n' ' '
    echo
    if [ "$PAUSE" = 1 ]; then
        printf 'Look at the panel, then press Enter for the next run... '
        read dummy
    else
        sleep 3
    fi
}

for book in $BOOKS; do
    [ -f "$book" ] || continue
    name=$(basename "$book")
    name=${name%.*}
    case "$book" in
    *.epub)
        start=$(start_for "$name")
        for mode in gl16 reagl; do
            for size in 36 52; do
                for css in fontface-justify fontface-ragged; do
                    run "$name-$mode-$size-$css" --show --mode $mode \
                        --size $size --font-dir fonts --css $css.css $start "$book"
                done
            done
        done
        for css in justify-hyphens ragged; do
            run "$name-gl16-36-$css" --show --mode gl16 --size 36 \
                --font-dir fonts --css $css.css $start "$book"
        done
        ;;
    *)
        for mode in gl16 reagl; do
            run "$name-$mode-36" --show --mode $mode --size 36 \
                --font-dir fonts "$book"
        done
        ;;
    esac
done

if [ -f "$LONG_BOOK" ]; then
    name=$(basename "$LONG_BOOK")
    name=${name%.*}
    start=$(start_for "$name")
    run "$name-store24" --show --mode gl16 --size 36 --store-mb 24 \
        --font-dir fonts --css fontface-justify.css $start "$LONG_BOOK"
    if [ "$SPIKE" != ./reader-spike ] && [ -x ./reader-spike ]; then
        run -b ./reader-spike "$name-shared-libmupdf" --show --mode gl16 \
            --size 36 --font-dir fonts --css fontface-justify.css $start \
            "$LONG_BOOK"
    fi
else
    echo "reader-spike-run: $LONG_BOOK missing, skipped the --store-mb 24 run" | tee -a "$OUT"
fi

echo "done: $RUN runs, results in $OUT, PGMs in pgm/"

#!/usr/bin/env bash
# Run Brother's filter over the test-page × option matrix.
# Output: fixtures/private/hbp/<case>.hbp + manifest.json  (gitignored)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
out="$root/fixtures/private/hbp"
ps="$out/ps"
mkdir -p "$out" "$ps"

# case | page | ps-size | options (space separated)
CASES=$(cat <<'M'
base|cmyk-patches|A4|pt=A4
white|white|A4|pt=A4
k100|k100|A4|pt=A4
grey-ramp|grey-ramp|A4|pt=A4
rgb-ramp|rgb-ramp|A4|pt=A4
text-10pt|text-10pt|A4|pt=A4
photo-like|photo-like|A4|pt=A4
q-plainfast|cmyk-patches|A4|pt=A4 md=Plain reso=PlainFast
q-plainnormal|cmyk-patches|A4|pt=A4 md=Plain reso=PlainNormal
q-plain-best|cmyk-patches|A4|pt=A4 md=Plain reso=Best
md-plainduplex|cmyk-patches|A4|pt=A4 md=PlainDuplex reso=PlainNormal
md-inkjet-normal|cmyk-patches|A4|pt=A4 md=Inkjet reso=Normal
md-inkjet-photo|cmyk-patches|A4|pt=A4 md=Inkjet reso=Photo
md-bp60-normal|cmyk-patches|A4|pt=A4 md=BrotherBP60Matte reso=Normal
md-bp60-photo|cmyk-patches|A4|pt=A4 md=BrotherBP60Matte reso=Photo
md-glossy-fast|cmyk-patches|A4|pt=A4 md=Glossy reso=Fast
md-glossy-photo|cmyk-patches|A4|pt=A4 md=Glossy reso=Photo
md-glossy-best|cmyk-patches|A4|pt=A4 md=Glossy reso=Best
md-bp71-fast|cmyk-patches|A4|pt=A4 md=BrotherGlossyR reso=Fast
md-bp71-photo|cmyk-patches|A4|pt=A4 md=BrotherGlossyR reso=Photo
md-bp71-best|cmyk-patches|A4|pt=A4 md=BrotherGlossyR reso=Best
md-transp-normal|cmyk-patches|A4|pt=A4 md=Transparencies reso=Normal
mono|cmyk-patches|A4|pt=A4 corm=Mono
mono-text|text-10pt|A4|pt=A4 corm=Mono
k100-mono|k100|A4|pt=A4 corm=Mono
duplex-none|duplex-4p|A4|pt=A4
duplex-long|duplex-4p|A4|pt=A4 md=PlainDuplex duplex=DuplexNoTumble
duplex-short|duplex-4p|A4|pt=A4 md=PlainDuplex duplex=DuplexTumble
duplex-long-d1|duplex-4p|A4|pt=A4 md=PlainDuplex duplex=DuplexNoTumble duplexmode=Duplex1
duplex-long-d2|duplex-4p|A4|pt=A4 md=PlainDuplex duplex=DuplexNoTumble duplexmode=Duplex2
duplex-none-pd|duplex-4p|A4|pt=A4 md=PlainDuplex
edge-a4|edge-marks|A4|pt=A4
edge-a4-bl|edge-marks|A4|pt=BrA4_B
edge-4x6|edge-marks|4x6|pt=BrPostC4x6_S
edge-4x6-bl|edge-marks|4x6|pt=BrPostC4x6_B md=Glossy reso=Photo
edge-4x6-bl-plain|edge-marks|4x6|pt=BrPostC4x6_B
dither|cmyk-patches|A4|pt=A4 ht=Dither
cm-natural|cmyk-patches|A4|pt=A4 cm=Natural
cm-none|cmyk-patches|A4|pt=A4 cm=None
ce-on|cmyk-patches|A4|pt=A4 ce=ON
sd-on|cmyk-patches|A4|pt=A4 sd=ON
bidir-off|cmyk-patches|A4|pt=A4 bidir=OFF
thick|cmyk-patches|A4|pt=A4 thick=Thick
sz-letter|cmyk-patches|Letter|pt=Letter
sz-a5|cmyk-patches|A5|pt=A5
sz-a6|cmyk-patches|A6|pt=A6
sz-4x6|cmyk-patches|4x6|pt=BrPostC4x6_S
sz-dl|cmyk-patches|DL|pt=EnvDL thick=Env
M
)

docker image inspect brj-rig-print >/dev/null 2>&1 || {
  echo "build the image first: docker build --platform linux/386 --build-context pkgs=fixtures/private/brother-pkgs -t brj-rig-print tools/rig/print" >&2; exit 1; }

tsv="$out/.manifest.tsv"; : > "$tsv"
jobs_max=${JOBS:-$(nproc)}
while IFS='|' read -r name page size opts; do
  [[ -n "$name" ]] || continue
  src="$ps/$page-$size.ps"
  [[ -s "$src" ]] || python3 -I "$here/pages.py" "$page" "$src" --size "$size"
  printf '%s\t%s\t%s\t%s\n' "$name" "$page" "$size" "$opts" >> "$tsv"
  # shellcheck disable=SC2086
  "$here/run-filter.sh" "$src" "$out/$name.hbp" $opts &
  while (( $(jobs -rp | wc -l) >= jobs_max )); do wait -n; done
done <<< "$CASES"
wait

python3 -I - "$tsv" "$out/manifest.json" <<'PY'
import json, os, sys
cases = []
for line in open(sys.argv[1]):
    name, page, size, opts = line.rstrip("\n").split("\t")
    o = dict(kv.split("=", 1) for kv in opts.split())
    f = os.path.join(os.path.dirname(sys.argv[2]), name + ".hbp")
    if not os.path.getsize(f):
        sys.exit(f"empty output: {f}")
    cases.append({"case": name, "page": page, "size": size, "options": o})
json.dump(cases, open(sys.argv[2], "w"), indent=1)
print(f"{len(cases)} cases -> {sys.argv[2]}")
PY
rm -f "$tsv"

#!/bin/sh
# Builds the browser viewer into a folder that any web server can serve.
#   worldgen/viewer/build.sh OUT_DIR H3_SOURCE_DIR H3_API_INCLUDE_DIR JSON_INCLUDE_DIR
# Needs Emscripten's emcc on the PATH.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$1 h3=$2 h3_api=$3 json=$4
mkdir -p "$out/obj"
# Builds the tables in, as CMakeLists.txt does.
for table in deposit_types periods magic_fields magic_zones; do
    { printf 'R"csv('; cat "$here/../data/$table.csv"; printf ')csv"\n'; } > "$out/obj/$table.inc"
done
flags="-O3 -msimd128 -fwasm-exceptions -ffp-contract=off"
for f in "$h3"/src/h3lib/lib/*.c; do
    emcc $flags -DBUILDING_H3 -I"$h3/src/h3lib/include" -I"$h3_api" -c "$f" \
        -o "$out/obj/$(basename "$f").o" &
done
for f in "$here"/../src/*.cpp "$here"/bindings.cpp; do
    em++ $flags -std=c++20 -I"$here/../include" -I"$here/../src" -I"$out/obj" -I"$h3_api" -I"$json" \
        -c "$f" -o "$out/obj/$(basename "$f").o" &
done
wait
em++ $flags "$out"/obj/*.o -o "$out/generator.js" \
    -sSINGLE_FILE=1 -sMODULARIZE=1 -sEXPORT_NAME=createGenerator -sENVIRONMENT=worker,node \
    -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=1MB \
    -sEXPORTED_FUNCTIONS=_wg_generate,_wg_follow,_wg_text,_wg_map,_wg_tile,_wg_land,_wg_save,_wg_open,_wg_save_people,_wg_people_bytes,_wg_open_people,_wg_deposits,_wg_deposit_types,_wg_settle,_wg_places,_wg_hexagon_lines,_wg_hexagons,_wg_hexagon,_wg_enchant -sEXPORTED_RUNTIME_METHODS=ccall,HEAPU8,FS -sFORCE_FILESYSTEM=1
rm -r "$out/obj"
cp "$here/worker.js" "$here/store.js" "$here/globe.js" "$out/"
# Stored planets and tiles are only good for the program that made them.
build=$(cat "$out/generator.js" "$out/worker.js" | sha256sum | cut -c1-12)
sed "s/@BUILD@/$build/" "$here/index.html" > "$out/index.html"

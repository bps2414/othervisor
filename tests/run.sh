#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Tests on the PC (Linux/WSL, clang 18), with ASan and UBSan:  tests/run.sh [test...]
# With no name, all of them: pose buttons handoff cycle hooks hmd2 config sound memory encoder bitrate packets network
# simulators jitter tv image lens menu numbers over web update. SANITIZE=thread looks for data races instead.
# TIMES=n repeats the network one; PHOTOS=folder says where the converter's photos are (default: logs).
cd "$(dirname "$0")/.." || exit 2
# A network of our own: the protocol ports are free and the broadcast does not leave this machine.
if [ -z "$OTHERVISOR_NET" ]; then
    case " ${*:-web} " in *" web "* | *" update "*) # what they download, while there is still a way out
        PYTHONDONTWRITEBYTECODE=1 python3 -c 'import sys
sys.path.insert(0, "ps5/service")
import build
build.fetch(build.TLS_URL, build.TLS_SHA256)
build.fetch(build.AUTHORITIES_URL, build.AUTHORITIES_SHA256)' || exit 1 ;;
    esac
    if unshare -rn true 2>/dev/null; then
        OTHERVISOR_NET=own exec unshare -rn bash tests/run.sh "$@"
    fi
    OTHERVISOR_NET=shared
fi
if [ "$OTHERVISOR_NET" = own ]; then
    ip link set lo up && ip link add d0 type dummy && ip addr add 10.77.0.1/24 brd + dev d0 &&
        ip link set d0 up && ip route add default dev d0 || OTHERVISOR_NET=shared
fi

mkdir -p /tmp/othervisor-tests
OUT=$(mktemp -d /tmp/othervisor-tests/XXXXXX) || exit 2
trap 'rm -rf "$OUT"' EXIT
mkdir -p "$OUT/data"
export PYTHONDONTWRITEBYTECODE=1
CHECKS="-g -O1 -fsanitize=address,undefined,float-cast-overflow -fno-sanitize=alignment -fno-sanitize-recover=all"
[ "$SANITIZE" != thread ] || CHECKS="-g -O1 -fsanitize=thread"
FLAGS="$CHECKS -mavx2 -Wall -Wextra -Ips5/libraries -Iprotocol -DOTHERVISOR_HOST -DOTHERVISOR_BUILD=\"test\" -DSTREAM_FOLDER=\"$OUT/data\""
LIBKERNEL="-Wno-incompatible-library-redeclaration"
ALL="pose buttons handoff cycle hooks hmd2 config sound memory encoder bitrate packets network simulators jitter tv image lens menu numbers over web update"
FAILED=""

c() { # object source [options]
    clang-18 $FLAGS "${@:3}" -c "$2" -o "$OUT/$1.o"
}
cpp() {
    clang++-18 $FLAGS -std=c++17 -Wno-keyword-macro "${@:3}" -c "$2" -o "$OUT/$1.o"
}
link() { # program objects...
    clang++-18 $CHECKS $(printf "$OUT/%s.o " "${@:2}") -lpthread -lm $LINK -o "$OUT/$1"
}
modules() { # what several tests use, compiled once
    for f in net pose pad sound config; do
        c $f ps5/libraries/stream_$f.c -Dsendto=host_sendto || return 1
    done
    c common ps5/libraries/common.c && c host tests/host.c $LIBKERNEL
}
client() { # the headset app's side, only for the tests that talk to it
    [ -e "$OUT/client.o" ] || cpp client quest/src/client.cpp
}

test_pose() {
    c t_pose tests/pose.c && link pose t_pose pose config common host && "$OUT/pose"
}
test_buttons() {
    c t_buttons tests/buttons.c && link buttons t_buttons pose pad config common host && "$OUT/buttons"
}
test_handoff() {
    c t_handoff tests/handoff.c && link handoff t_handoff pose pad config common host && "$OUT/handoff"
}
test_cycle() { # stream_cycle.c includes stream_main.c, which has its own of what host.c stands in for
    c host_cycle tests/host.c $LIBKERNEL -Dvenc_size=host_venc_size -Dstream_status=host_status -Dstream_fps=host_fps \
        -Dnet_may_call=host_may_call -Dstream_mark=host_mark &&
        c t_cycle tests/stream_cycle.c $LIBKERNEL && c stream_config ps5/libraries/stream_config.c &&
        link cycle t_cycle stream_config common host_cycle && "$OUT/cycle"
}
test_hooks() { # hooks.c included whole: only its reading of the game files is called
    python3 -c 'import sys, re, pathlib
sys.path[:0] = ["ps5/libraries", "ps5/link"]
import build
names = re.findall(r"^ +(?:HOOK|OPTIONAL|KNOWN)\((\w+)\)", pathlib.Path("ps5/libraries/hooks.c").read_text(), re.M)
pathlib.Path(sys.argv[1], "nids.h").write_text("".join(f"#define NID_{n} \"{build.nid(n)}\"\n" for n in names))' "$OUT" &&
    c t_hooks tests/hooks.c $LIBKERNEL -fno-pie -I"$OUT" &&
        LINK="-no-pie -Wl,--unresolved-symbols=ignore-all" link hooks t_hooks common host && "$OUT/hooks"
}
test_hmd2() {
    c t_hmd2 tests/hmd2.c && link hmd2 t_hmd2 common host && "$OUT/hmd2"
}
test_config() { # stream_link.c names half of libSceHmd2, which this test does not call
    c t_config tests/config.c $LIBKERNEL -fno-pie &&
        LINK="-no-pie -Wl,--unresolved-symbols=ignore-all" link config t_config config common host &&
        "$OUT/config"
}
test_sound() { # stream_link.c again, for what it does with the sound of the game
    c t_sound tests/sound.c $LIBKERNEL -fno-pie &&
        LINK="-no-pie -Wl,--unresolved-symbols=ignore-all" link sound_test t_sound config common host &&
        "$OUT/sound_test"
}
test_memory() { # the real stream_os.c in place of what host.c imitates
    c host_memory tests/host.c $LIBKERNEL -Dos_read_file=host_read_file \
        -Dos_write_file=host_write_file -Dos_unix_time=host_unix_time -Dos_thread=host_thread &&
        c t_memory tests/memory.c $LIBKERNEL && link memory t_memory common host_memory &&
        "$OUT/memory"
}
test_encoder() {
    c t_encoder tests/encoder.c -Dvenc_size=own_venc_size && link encoder t_encoder config common host && "$OUT/encoder"
}
test_bitrate() {
    c t_bitrate tests/bitrate.c -Dsendto=host_sendto && link bitrate t_bitrate pose pad config common host &&
        "$OUT/bitrate"
}
test_packets() { # NaN in the buttons is already checked by buttons.c; here it would hide the rest
    c pad_loose ps5/libraries/stream_pad.c -fno-sanitize=float-cast-overflow &&
        c t_ps5 tests/packets_ps5.c $LIBKERNEL &&
        link packets_ps5 t_ps5 pose pad_loose config common host &&
        cpp t_headset tests/packets_headset.cpp && link packets_headset t_headset || return 1
    "$OUT/packets_ps5"
    local first=$?
    "$OUT/packets_headset" && return $first
}
test_network() {
    client && cpp t_network tests/network.cpp && link network t_network net pose pad sound config common host client ||
        return 1
    for i in $(seq "${TIMES:-1}"); do "$OUT/network" || return 1; done
}
test_simulators() {
    client && cpp t_simulators tests/simulators.cpp &&
        link simulators t_simulators net pose pad sound config common host client &&
        python3 tests/simulators.py "$OUT/simulators" "$OUT" ${OTHERVISOR_NET#shared}
}
test_jitter() {
    cpp t_jitter tests/jitter.cpp && link jitter t_jitter && "$OUT/jitter"
}
test_tv() {
    c t_tv tests/tv.c && c image ps5/libraries/stream_image.c && link tv t_tv image config common host &&
        "$OUT/tv" || return 1
    [ -z "$TV_PHOTO" ] || "$OUT/tv" $TV_PHOTO # "photo.bin width height slices out.ppm info"
}
test_image() { # photo.txt next to photo.bin says "width height slices"; without it, 4000 2040 1
    local photo shape found="" result=0
    for photo in "${PHOTOS:-logs}"/{photo,foto}*.bin; do # foto*: dumps taken before the rename
        [ -e "$photo" ] || continue
        if [ -z "$found" ]; then
            c t_image tests/image.c && c image ps5/libraries/stream_image.c &&
                link image_test t_image image common host || return 1
            found=1
        fi
        shape=$(cat "${photo%.bin}.txt" 2>/dev/null) || shape="4000 2040 1"
        "$OUT/image_test" "$photo" $shape "$OUT/image.nv12" || result=1
    done
    [ -n "$found" ] || echo "image: skipped, no photo*.bin from the console in ${PHOTOS:-logs}/"
    return $result
}
test_lens() {
    c t_lens tests/lens.c && link lens t_lens && "$OUT/lens"
}
test_web() { # the service built for this computer; Mbed TLS is downloaded into build/ the first time
    python3 ps5/service/build.py --host "$OUT/service" "$OUT/web" && python3 tests/service_web.py "$OUT/service" "$OUT/web"
}
test_update() { # update.c with keys made here; Mbed TLS as the service uses it, built for this computer
    local keys="$OUT/keys" built name
    mkdir -p "$keys"
    for name in main reserve other; do
        openssl ecparam -name prime256v1 -genkey -noout -out "$keys/$name.pem" &&
            openssl ec -in "$keys/$name.pem" -pubout -out "$keys/$name.pub" 2>/dev/null || return 1
    done
    cat "$keys/main.pub" "$keys/reserve.pub" >"$keys/both.pub"
    built=$(python3 -c 'import sys, pathlib
sys.path.insert(0, "ps5/service")
import build
keys = pathlib.Path(sys.argv[1])
(keys / "update_keys.h").write_text(build.keys_header(build.update_keys(keys / "both.pub")))
include, objects = build.tls_objects("clang-18", ["-g"], "host")
print(f"-I{include}", *objects)' "$keys") || return 1
    read -r include objects <<<"$built"
    c t_update tests/update.c $LIBKERNEL "$include" -I"$keys" -D_GNU_SOURCE \
        -DOTHERVISOR_VERSION='"0.2.2"' -DOTHERVISOR_APP='"0.2.1"' &&
        LINK="$objects" link update t_update common host && "$OUT/update" "$keys"
}
test_menu() {
    cpp t_menu tests/menu.cpp && link menu t_menu && "$OUT/menu"
}

test_over() {
    c t_over tests/over.c && c image ps5/libraries/stream_image.c && link over t_over image common host && "$OUT/over"
}
test_numbers() {
    cpp t_numbers tests/numbers.cpp && link numbers t_numbers && "$OUT/numbers"
}

modules || exit 1
for name in ${@:-$ALL}; do
    if ! declare -F "test_$name" >/dev/null; then
        echo "unknown test: $name (there are: $ALL)"
        exit 2
    fi
    "test_$name" || FAILED="$FAILED $name"
done
if [ -n "$FAILED" ]; then
    echo "FAILED:$FAILED"
    exit 1
fi
echo "all passed"

#!/bin/sh
# Host-side smoke tests against the synthetic fixture.
set -e
cd "$(dirname "$0")/.."

fail=0
check() {
    desc="$1"; want="$2"; got="$3"
    if [ "$got" = "$want" ]; then
        echo "ok   - $desc"
    else
        echo "FAIL - $desc"
        echo "  want: $want"
        echo "  got:  $got"
        fail=1
    fi
}

check "fixture parses, 2 code entries" \
    "CODE: 2 entries (bytecode v15 layout)" \
    "$(./gmlrun info tests/fixture.win | grep '^CODE:')"

check "string table resolves" \
    "STRG: 11 strings" \
    "$(./gmlrun info tests/fixture.win | grep '^STRG:')"

check "display name from GEN8" \
    "GEN8: name='gmlvm-fixture' display='GMLVM Fixture' file='fixture.win' config='Default'" \
    "$(./gmlrun info tests/fixture.win | grep '^GEN8: name')"

check "script call: add(20,22)" \
    "= 42" \
    "$(./gmlrun call tests/fixture.win gml_Script_add 20 22)"

check "script call: main -> string concat + globals + branch" \
    "= \"hello world\"" \
    "$(./gmlrun call tests/fixture.win gml_Script_main)"

python3 tests/gen_fixture.py tests/fixture_v16.win --v16

check "v16 float constants and dup return 42" \
    "= 42" \
    "$(./gmlrun call tests/fixture_v16.win v16_float)"

check "v16 string literal returns text" \
    "= \"hello v16\"" \
    "$(./gmlrun call tests/fixture_v16.win v16_string)"

check "v16 comparison branch returns 1" \
    "= 1" \
    "$(./gmlrun call tests/fixture_v16.win v16_cmp)"

python3 tests/gen_fixture.py tests/fixture_v16linked.win --v16linked

check "v16 linked: main runs script calls and globals" \
    "= 2" \
    "$(./gmlrun call tests/fixture_v16linked.win v16_main)"

check "v16 linked: instance variable round trip" \
    "= 42" \
    "$(./gmlrun call tests/fixture_v16linked.win v16_selfvar)"

check "v16 linked: nested script call returns 8" \
    "= 8" \
    "$(./gmlrun call tests/fixture_v16linked.win gml_Script_f1)"

check "v16 linked: unsupported reference type is explicit" \
    "call failed: unsupported variable reference type" \
    "$(./gmlrun call tests/fixture_v16linked.win v16_badtype 2>&1 | sed 's/ (pc=.*//')"

check "v16 linked: locals and arguments run" \
    "= 42" \
    "$(./gmlrun call tests/fixture_v16linked.win gml_Script_sub2 64 22)"

check "v16 linked: local store and load round trip" \
    "= 42" \
    "$(./gmlrun call tests/fixture_v16linked.win v16_localuse)"

check "v16 linked: CALL pops argument zero first (subtraction)" \
    "= 42" \
    "$(./gmlrun call tests/fixture_v16linked.win v16_main2)"

check "v16 linked: unlinked local reference is explicit" \
    "call failed: unlinked variable load" \
    "$(./gmlrun call tests/fixture_v16linked.win v16_local 2>&1 | sed 's/ (pc=.*//')"

python3 tests/gen_fixture.py tests/fixture_scene.win --scene

check "scene: startup room and placements from binary ROOM table" \
    "$(printf "scene: room 1 (GEN8 order), 3 placements\n  instance 100001: object 0 create=1 step=41 draw=41 cc_calls=0 status=42\n  instance 100002: object 1 create=1 step=41 draw=41 cc_calls=1 status=207\n  instance 100004: object 0 create=1 step=41 draw=41 cc_calls=1 status=142\n  draw commands (last frame): 10")" \
    "$(./gmlrun scene tests/fixture_scene.win 41 room)"

check "scene: frame dispatch follows documented subtype order, not list order" \
    "$(printf "scene: room 0 (explicit), 2 placements\n  instance 100000: object 2 create=0 step=0 draw=0 cc_calls=0 status=0\n  instance 100003: object 3 create=1 step=9 draw=9 cc_calls=0 status=4629420\n  draw commands (last frame): 0")" \
    "$(./gmlrun scene tests/fixture_scene.win 3 room 0)"

check "scene: OBJT-bound create/step/draw dispatch over 41 frames" \
    "$(printf "scene: 3 objects\n  object 0: create=1 step=41 draw=41 codes=0/1/2 status=42\n  object 1: create=1 step=41 draw=41 codes=3/4/5 status=206\n  object 2: create=0 step=0 draw=0 codes=-1/-1/-1 status=0\n  draw commands (last frame): 6")" \
    "$(./gmlrun scene tests/fixture_scene.win 41)"

python3 tests/gen_fixture.py tests/fixture_diag_unresolved.win --scene-unresolved

check "diagnostic: supported synthetic archive completes 60 frames" \
    "diagnostic: frames: 60 frames dispatched for 3 instances" \
    "$(./gmlrun diagnose tests/fixture_scene.win | grep 'frames:')"

check "diagnostic: unresolved call stops at the create stage" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_diag_unresolved.win | grep -c 'STOPPED at stage 4: create: instance 0 (object 0) failed: unresolved function \[name withheld\]')"

check "diagnostic: report never carries game strings" \
    "0" \
    "$(./gmlrun diagnose tests/fixture_diag_unresolved.win | grep -c 'fixture_private_sound')"

python3 tests/gen_fixture.py tests/fixture_catalog_call.win --scene-catalog-call

check "diagnostic: public catalog builtin is named in the report" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_catalog_call.win | grep -c 'failed: unresolved builtin: audio_play_sound')"

check "diagnostic: catalog builtin keeps the structured code line" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_catalog_call.win | grep -c 'VM-22: CODE 0, pc=0x000254, opcode=0xd9')"

check "diagnostic: unresolved call reports only name-free shape facts" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_diag_unresolved.win | grep -c 'call: name_len=21 args=1 script_prefix=0')"

python3 tests/gen_fixture.py tests/fixture_prefixed_script.win --scene-prefixed-script

check "scene: prefixed CODE entry resolves an unprefixed call name" \
    "1" \
    "$(./gmlrun scene tests/fixture_prefixed_script.win 41 room | grep -c 'instance 100004: object 0 create=1 step=41 draw=41 cc_calls=1 status=142')"

check "diagnostic: prefixed-script fixture completes 60 frames" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_prefixed_script.win | grep -c 'diagnostic completed')"

python3 tests/gen_fixture.py tests/fixture_steam_status.win --scene-steam-status

check "scene: Steam status is false with no Steam integration" \
    "1" \
    "$(./gmlrun scene tests/fixture_steam_status.win 41 room | grep -c 'instance 100001: object 0 create=1 step=41 draw=41 cc_calls=0 status=81$')"

for ini_case in reads double closed path type write arity section key default; do
    python3 tests/gen_fixture.py "tests/fixture_ini_$ini_case.win" "--scene-ini-$ini_case"
done
check "scene: INI returns typed defaults, false existence checks and empty close text" \
    "1" \
    "$(./gmlrun scene tests/fixture_ini_reads.win 41 room | grep -c 'instance 100001: object 0 create=1 step=41 draw=41 cc_calls=0 status=62$')"
for ini_case in double closed path type arity section key default; do
    case "$ini_case" in
        double) code=56; builtin=ini_open ;;
        closed) code=57; builtin=ini_read_real ;;
        path) code=58; builtin=ini_open ;;
        type) code=55; builtin=ini_open ;;
        arity) code=59; builtin=ini_read_real ;;
        section) code=60; builtin=ini_read_real ;;
        key) code=61; builtin=ini_read_real ;;
        default) code=62; builtin=ini_read_real ;;
    esac
    output=$(./gmlrun diagnose "tests/fixture_ini_$ini_case.win")
    check "diagnostic: INI rejects $ini_case with fixed reason" "1" \
        "$(printf '%s\n' "$output" | grep -c "diagnostic: VM-$code:")"
    check "diagnostic: names the public builtin for $ini_case" "1" \
        "$(printf '%s\n' "$output" | grep -c "diagnostic: builtin: $builtin$")"
    check "diagnostic: no logical names for $ini_case" "0" \
        "$(printf '%s\n' "$output" | grep -Ec '(one|two|no)\.ini')"
done
check "diagnostic: INI writes are unsupported" "1" \
    "$(./gmlrun diagnose tests/fixture_ini_write.win | grep -c 'unresolved builtin: ini_write_string$')"

for room_case in next last persistent instance-persistent reentrant initial-failure; do
    python3 tests/gen_fixture.py "tests/fixture_transition_$room_case.win" "--scene-room-$room_case"
done
room_scene=$(./gmlrun scene tests/fixture_transition_next.win 2 room)
check "scene: transition follows GEN8 order, not numeric room order" "1" \
    "$(printf '%s\n' "$room_scene" | grep -c '^scene: room 0 (GEN8 order), 1 placements$')"
check "scene: deferred transition preserves lifecycle order and resets instance state" "1" \
    "$(printf '%s\n' "$room_scene" | grep -c 'create=1 step=0 draw=1 cc_calls=1 status=912345678$')"
check "diagnostic: completes the transition in the original two-room fixture" "1" \
    "$(./gmlrun diagnose tests/fixture_transition_next.win | grep -c 'diagnostic completed')"
check "diagnostic: missing GEN8 successor stops explicitly" "1" \
    "$(./gmlrun diagnose tests/fixture_transition_last.win | grep -c 'VM-64:')"
check "diagnostic: persistent room stops explicitly" "1" \
    "$(./gmlrun diagnose tests/fixture_transition_persistent.win | grep -c 'room or runtime persistence is unsupported')"
check "diagnostic: persistent instance stops explicitly" "1" \
    "$(./gmlrun diagnose tests/fixture_transition_instance-persistent.win | grep -c 'outgoing persistent object is unsupported')"
check "diagnostic: initial room-code failure is identified before frames" "1" \
    "$(./gmlrun diagnose tests/fixture_transition_initial-failure.win | grep -c 'stage 4: room creation code')"
room_ok=$(./gmlrun diagnose tests/fixture_transition_next.win)
check "diagnostic: room lifecycle and terminal markers are ordered" \
    "room: initial lifecycle begin|room: initial lifecycle complete|room: deferred transition begin|room: completed one deferred transition|terminal: completed" \
    "$(printf '%s\n' "$room_ok" | sed -n 's/^diagnostic: \(room: initial lifecycle .*\|room: .*transition.*\|terminal: completed\)$/\1/p' | paste -sd '|' -)"
room_failed=$(./gmlrun diagnose tests/fixture_transition_initial-failure.win)
check "diagnostic: initial failure has phase and halted status, not completion" \
    "room: initial lifecycle begin|terminal: halted at stage 4" \
    "$(printf '%s\n' "$room_failed" | sed -n 's/^diagnostic: \(room: initial lifecycle .*\|room: .*transition.*\|terminal: .*\)$/\1/p' | paste -sd '|' -)"
room_reentrant=$(./gmlrun diagnose tests/fixture_transition_reentrant.win)
check "diagnostic: transition failure does not report completed transition" \
    "room: deferred transition begin|terminal: halted at stage 5" \
    "$(printf '%s\n' "$room_reentrant" | sed -n 's/^diagnostic: \(room: .*transition.*\|terminal: .*\)$/\1/p' | paste -sd '|' -)"
check "diagnostic: Room End cannot request a reentrant transition" "1" \
    "$(./gmlrun diagnose tests/fixture_transition_reentrant.win | grep -c 'VM-63:')"

for scpt_case in alias duplicate bad-code conflict native-conflict empty case bad-name bad-ptr bad-count; do
    python3 tests/gen_fixture.py "tests/fixture_scpt_$scpt_case.win" "--scene-scpt-$scpt_case"
done
check "scene: exact SCPT alias reaches its CODE target" "1" \
    "$(./gmlrun scene tests/fixture_scpt_alias.win 41 room | grep -c 'instance 100004: object 0 create=1 step=41 draw=41 cc_calls=1 status=142$')"
for scpt_case in duplicate conflict native-conflict; do
    check "diagnostic: ambiguous SCPT $scpt_case is rejected" "1" \
        "$(./gmlrun diagnose "tests/fixture_scpt_$scpt_case.win" | grep -c 'VM-67:')"
done
for scpt_case in bad-code bad-name bad-ptr bad-count; do
    check "diagnostic: malformed SCPT $scpt_case is rejected" "1" \
        "$(./gmlrun diagnose "tests/fixture_scpt_$scpt_case.win" | grep -c 'VM-66:')"
done
check "diagnostic: no-code SCPT mapping is not executed" "1" \
    "$(./gmlrun diagnose tests/fixture_scpt_empty.win | grep -c 'call resource: SCPT name has no code')"
check "diagnostic: case mismatch is not an SCPT alias" "1" \
    "$(./gmlrun diagnose tests/fixture_scpt_case.win | grep -c 'call resource: no exact SCPT match')"

python3 tests/gen_fixture.py tests/fixture_os_language.win --scene-os-language

python3 tests/gen_fixture.py tests/fixture_audio_chan.win --scene-audio-chan
python3 tests/gen_fixture.py tests/fixture_random.win --scene-random

check "diagnostic: audio_channel_num call runs through startup" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_audio_chan.win | grep -c 'diagnostic completed')"

check "diagnostic: random family calls run through startup" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_random.win | grep -c 'diagnostic completed')"

check "diagnostic: os_get_language call runs through startup" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_os_language.win | grep -c 'diagnostic completed')"

python3 tests/gen_fixture.py tests/fixture_string_length.win --scene-string-length
check "scene: string_length counts UTF-8 code points instead of bytes" \
    "1" \
    "$(./gmlrun scene tests/fixture_string_length.win 41 room | grep -c 'instance 100001: object 0 create=1 step=41 draw=41 cc_calls=0 status=49$')"

python3 tests/gen_fixture.py tests/fixture_upper_bad.win --scene-upper-bad-arg

check "diagnostic: string_upper is registered and rejects a non-string argument" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_upper_bad.win | grep -c 'VM-48: CODE 0, pc=0x000254, opcode=0xd9')"

python3 tests/gen_fixture.py tests/fixture_array_ref.win --scene-array-ref

check "diagnostic: unsupported variable reference reports numeric type and instance" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_array_ref.win | grep -c 'var: ref_type=0x80 inst=-1')"

python3 tests/gen_fixture.py tests/fixture_array_rt.win --scene-array-roundtrip
python3 tests/gen_fixture.py tests/fixture_array_target.win --scene-array-bad-target

check "scene: global array element round trips through pop and push" \
    "$(printf '  instance 100001: object 0 create=1 step=41 draw=41 cc_calls=0 status=83\n  instance 100004: object 0 create=1 step=41 draw=41 cc_calls=1 status=183')" \
    "$(./gmlrun scene tests/fixture_array_rt.win 41 room | grep -E 'instance 10000[14]:')"

python3 tests/gen_fixture.py tests/fixture_global_exists.win --scene-global-exists

check "scene: variable_global_exists is true for a stored global and false for a missing one" \
    "$(printf '  instance 100001: object 0 create=1 step=41 draw=41 cc_calls=0 status=82\n  instance 100004: object 0 create=1 step=41 draw=41 cc_calls=1 status=182')" \
    "$(./gmlrun scene tests/fixture_global_exists.win 41 room | grep -E 'instance 10000[14]:')"

check "diagnostic: array roundtrip fixture completes 60 frames" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_array_rt.win | grep -c 'diagnostic completed')"

check "diagnostic: unmodelled array instance target stops with its numeric field" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_array_target.win | grep -c 'var: ref_type=0x00 inst=7')"

check "diagnostic: archive without a startup room stops at room stage" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_v16linked.win | grep -c 'STOPPED at stage 2')"

python3 tests/gen_fixture.py tests/fixture_bad_insn.win --scene-bad-insn
python3 tests/gen_fixture.py tests/fixture_quote_name.win --scene-quote-name
python3 tests/gen_fixture.py tests/fixture_stack_fail.win --scene-stack-fail

check "diagnostic: structured reason for an unresolved call" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_diag_unresolved.win | grep -c 'VM-22: CODE 0, pc=0x000254, opcode=0xd9')"

check "diagnostic: rejected instruction reports its code, entry and opcode" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_bad_insn.win | grep -c 'failed: instruction outside the linked v16 subset')"

check "diagnostic: rejected instruction structured line" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_bad_insn.win | grep -c 'VM-27: CODE 0, pc=0x000250, opcode=0x7f')"

check "diagnostic: quote-bearing synthetic name stays withheld" \
    "0" \
    "$(./gmlrun diagnose tests/fixture_quote_name.win | grep -c 'fixture_unimplemented')"

check "diagnostic: quote-bearing name still yields the structured code" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_quote_name.win | grep -c 'VM-22: CODE 0, pc=0x000254, opcode=0xd9')"

check "diagnostic: stack failure reports its code and opcode" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_stack_fail.win | grep -c 'VM-20: CODE 0, pc=0x000250, opcode=0x9e')"

python3 tests/gen_fixture.py tests/fixture_branch_flag.win --scene-branch-flag
python3 tests/gen_fixture.py tests/fixture_branch_magic.win --scene-branch-magic

check "diagnostic: branch with the Int23 flag bit validates and runs" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_branch_flag.win | grep -c 'diagnostic completed: no unsupported startup operation in the first 60 frames')"

check "scene: flagged branch skips the wrong write" \
    "1" \
    "$(./gmlrun scene tests/fixture_branch_flag.win 41 room | grep -c 'instance 100001: object 0 create=1 step=41 draw=41 cc_calls=0 status=42')"

check "diagnostic: popenv exit magic validates, then stops execution structured" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_branch_magic.win | grep -c 'STOPPED at stage 4: create: instance 0 (object 0) failed: popenv exit magic branch not supported')"

check "diagnostic: magic branch structured line" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_branch_magic.win | grep -c 'VM-49: CODE 0, pc=0x000250, opcode=0xb6')"

python3 tests/gen_fixture.py tests/fixture_link_scale.win --scene-link-scale
check "scene: startup links beyond prior table ceilings and executes nested calls" \
    "$(printf 'scene: room 1 (GEN8 order), 3 placements\n  instance 100001: object 0 create=1 step=41 draw=41 cc_calls=0 status=42\n  instance 100002: object 1 create=1 step=41 draw=41 cc_calls=1 status=207\n  instance 100004: object 0 create=1 step=41 draw=41 cc_calls=1 status=142\n  draw commands (last frame): 10')" \
    "$(./gmlrun scene tests/fixture_link_scale.win 41 room)"

python3 tests/gen_fixture.py tests/fixture_nonfirst.win --scene-nonfirst
python3 tests/gen_fixture.py tests/fixture_missing_start.win --scene-unresolved-start
check "Game Start: skips a non-first room with the same event binding" \
    "1" \
    "$(./gmlrun scene tests/fixture_nonfirst.win 41 room 1 | grep -c 'cc_calls=1 status=206')"
check "Game Start: diagnostic stops before frames on an unsupported call" \
    "1" \
    "$(./gmlrun diagnose tests/fixture_missing_start.win | grep -c 'stage 4: game start: instance 1 (object 1) failed: unresolved function')"

python3 tests/gen_fixture.py tests/fixture_startup.win --startup

check "startup: two objects created, step+draw per object per frame" \
    "$(printf "room 'boot': create=2 step=82 draw=82\n  object boot: counter=42 status=42\n  object lamp: counter=305 status=7")" \
    "$(./gmlrun startup tests/fixture_startup.win 41)"

check "startup: zero frames runs Create only" \
    "$(printf "room 'boot': create=2 step=0 draw=0\n  object boot: counter=1 status=0\n  object lamp: counter=100 status=0")" \
    "$(./gmlrun startup tests/fixture_startup.win 0)"

check "startup: changing explicit room order overrides CODE order" \
    "$(printf "room 'alt': create=1 step=2 draw=2\n  object alt: counter=21 status=7")" \
    "$(./gmlrun startup tests/fixture_startup.win 2 alt)"

for count in -1 nonsense 601; do
    status=0
    output=$(./gmlrun startup tests/fixture_startup.win "$count" 2>&1) || status=$?
    if [ "$status" -ne 2 ]; then
        echo "FAIL - startup accepts invalid frame count: $count"
        fail=1
    fi
    check "startup rejects invalid frame count: $count" \
        "startup requires a frame count from 0 to 600" \
        "$output"
done

exit $fail

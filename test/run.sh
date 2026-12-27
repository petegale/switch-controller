#!/usr/bin/env zsh
# Runs the firmware of the touchscreen and the switch units together on a computer, on a pretend
# NMEA 2000 network with pretend relays and fuses, and checks what they do. Takes a few seconds.
#   test/run.sh            everything
#   test/run.sh sun loss   only these
# Works on a Mac and on Linux. Needs zsh and clang (on Ubuntu: apt install zsh clang).
# Needs the libraries PlatformIO downloads, so build the firmware once first. The switch unit's
# project is looked for next to this one: set SWITCH_UNIT if it's somewhere else.
set -e
cd ${0:A:h}
SC=${PWD:h}
for d in $SWITCH_UNIT $SC/../switch-bank-waveshare $SC/../kelpie-switch-bank-waveshare; do [ -d $d/src ] && SU=${d:A} && break; done
[ -n "$SU" ] || { echo "Set SWITCH_UNIT to the switch unit's project folder"; exit 1; }
L=$SC/.pio/libdeps/lcd_5b
[ -d $L ] || { echo "Build the firmware first: pio run -e lcd_5b"; exit 1; }
B=$SC/.pio/test; N=$B/n2k
rm -rf $B/su $B/sc $N; mkdir -p $B/su $B/sc $N
cp $SU/src/*.(cpp|h) $SU/include/config.h $B/su/
cp $SC/src/*.(cpp|h) $B/sc/
cat screen_hooks.inc >> $B/sc/main.cpp
echo '#include "host.h"
EXP float sc_lat() { return boatLat; }' >> $B/sc/sun_off.cpp
echo '#include "host.h"
EXP int su_addr() { return NMEA2000.GetN2kSource(); }' >> $B/su/main.cpp

if [ "$(uname)" = Darwin ]; then
    CC=(clang++) LIB=(-dynamiclib -undefined dynamic_lookup) HOST=() CLK=()
else
    # -Bsymbolic: each pretend device uses its own copy of everything, as on a Mac.
    # -U: on Linux the NMEA 2000 library reads the real clock, so hide that it's Linux and it
    # uses the tests' clock instead.
    CC=(clang++ -fPIC) LIB=(-shared -Wl,-Bsymbolic) HOST=(-rdynamic -ldl) CLK=(-U__linux__ -U__linux -Ulinux)
fi
CC+=(-std=gnu++17 -O1 -w)
C=($CC $CLK -fvisibility=hidden -Iinc -I$L/NMEA2000-library/src -I$L/ArduinoJson/src -DARDUINOJSON_ENABLE_ARDUINO_STRING=0)
A=(-include Arduino.h)
jobs_=()
go() { "$@" & jobs_+=($!); }
finish() { for j in $jobs_; do wait $j; done; jobs_=(); }

for f in N2kMsg N2kStream N2kMessages N2kTimer N2kGroupFunction N2kGroupFunctionDefaultHandlers NMEA2000; do
    go $C -include cstdint -include cstring -c $L/NMEA2000-library/src/$f.cpp -o $N/$f.o
done
go $C $A -DIS_SU -I$B/su -c stub_board.cpp -o $B/su/common.o
for f in main io; do go $C $A -I$B/su -c $B/su/$f.cpp -o $B/su/$f.o; done
go $C $A -I$B/sc -c stub_board.cpp -o $B/sc/common.o
go $C $A -I$B/sc -c stub_screen.cpp -o $B/sc/stub.o
go $C -I$B/sc -c $B/sc/sun.cpp -o $B/sc/sun.o
for f in main units rules sun_off unit_settings alerts panel_config; do go $C $A -include sys/time.h -I$B/sc -c $B/sc/$f.cpp -o $B/sc/$f.o; done
go $CC network.cpp $HOST -o $B/host
go $CC $A -DLV_CONF_INCLUDE_SIMPLE -DPI=3.14159265 -Dps_malloc=malloc -Iinc_clock -I$SC/src -I$L/lvgl clock.cpp -o $B/clocktest
go $CC $A -DLV_CONF_INCLUDE_SIMPLE -DPI=3.14159265 -Dps_malloc=malloc -Iinc_clock -I$SC/src -I$L/lvgl history_test.cpp -o $B/histtest
mkdir -p $B/bmv; cp $SC/src/bmv.(cpp|h) $B/bmv/   # apart from the real net.h
go $CC -Iinc_bmv -I$B/bmv bmv_test.cpp -o $B/bmvtest
finish
for u in su sc; do go clang++ $LIB $B/$u/*.o $N/*.o -o $B/$u.dylib; done
go $CC $CLK $A -Iinc -I$B/su -I$L/NMEA2000-library/src can.cpp $B/su/n2k_twai.cpp $N/*.o -o $B/can_su
go $CC $CLK $A -DSCREEN -Iinc -I$B/sc -I$L/NMEA2000-library/src can.cpp $B/sc/n2k_twai.cpp $N/*.o -o $B/can_sc
finish

T=($@)
rm -f $B/*.txt(N)
[ $#T -gt 0 ] || T=(basic loss timer board clock alerts units sun keep night layout bypass wrap fixes failed live unit clash chtest buzzer alarm share sense supply clocktest histtest bmvtest can_su can_sc)
for t in $T; do
    # "finished" is only written if the test got to its end, not if it crashed
    if [ -x $B/$t ]; then R=($B/$t); else R=($B/host $B $t); fi
    { $R > $B/$t.txt 2>&1 || [ $? -lt 100 ] && echo finished >> $B/$t.txt; } &
done
wait
bad=0
for t in $T; do
    p=$(grep -c ^PASS $B/$t.txt) || true
    if grep -q ^FAIL $B/$t.txt || ! grep -q ^finished $B/$t.txt || [ $p = 0 ]; then bad=1; echo "FAILED  $t"; grep -v ^PASS $B/$t.txt | sed 's/^/        /'; else echo "ok      $t ($p checks)"; fi
done
exit $bad

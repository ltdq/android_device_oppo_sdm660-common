#!/vendor/bin/sh
# SPDX-License-Identifier: Apache-2.0

case "$1" in
    16051)
        case "$(cat /proc/oppoVersion/modemType)" in
            7|8|9|10) bdf=16051_second ;;
            *) bdf=16051 ;;
        esac
        ;;
    16103|16118)
        # These boards have no WLAN ID GPIOs and use the second calibration.
        bdf=16103_second
        ;;
    17011|17021)
        bdf=$1
        ;;
    *) exit 1 ;;
esac

setprop vendor.wlan.bdf "$bdf"

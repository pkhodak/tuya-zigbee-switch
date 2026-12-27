# Firmware 1.1.3-pk2

1.1.3-pk1 (25 Dec 2026) plus romasku PR #605, unchanged: a relay change is reported again 0.5 s and 2 s after it
happens. Without it, a switch whose button is bound to another switch's relay (the kitchen pair) lost the report of
its own relay after a press, and Home Assistant kept the old state (romasku issue #548). It's the source of the
firmware for the Tuya M8 wall switches from 27 Dec 2026: romasku's
[tuya-zigbee-switch](https://github.com/romasku/tuya-zigbee-switch) at `c02f5ff5` plus the changes below. It's a personal
build, not a romasku release. `git diff c02f5ff5` shows everything.

| Change | Files | Upstream |
|---|---|---|
| Device support for the M8-01…04 switches (TS0001 / TS0726 with backlight) | `device_db.yaml` | #603 (only the names differ) |
| Single-button cover switch `X<pin><pull>`, with the SONOFF MINI-ZBRBS motor status | `src/zigbee/cover_switch_cluster.*`, `config_parser.c`, `button.*`, HAL report callback, tests | #607, #608 |
| NWK frame counter starts above what stock firmware reached | `src/telink/hal/zigbee_network.c` | the change proposed in #557 |
| Route requests over one-way links ignored | `src/telink/hal/zigbee_routing.c` | #606 (same check, packaged differently) |
| Route guard, quiet mode during coordinator outages, quick resend of blind commands lost at the first hop, blind commands without APS acknowledgement | `src/telink/hal/zigbee_routing.c`, `zigbee_zcl.c` | not submitted |
| A full-length `device_config` write no longer puts its terminator past the buffer | `src/zigbee/basic_cluster.c` | not submitted |
| Relay state reported again 0.5 s and 2 s after each change (a relay report the SDK drops is never retried) | `src/zigbee/relay_cluster.*`, stub, tests | #605, cherry-picked unchanged |

## Build

Telink toolchain and SDK 3.7.2.0, once, from the top folder (Linux x86-64):

```sh
make telink/tools/all
```

Then, in `src/telink`, for each model:

```sh
make clean
make build VERSION_STR=1.1.3-pk2 FILE_VERSION=0x11033021 DEVICE_TYPE=router \
  CONFIG_STR='<default config>' IMAGE_TYPE=<image type> BIN_FILE=<name>.bin
python3 make_ota.py create-ota --manufacturer-id 4417 --image-type <image type> <name>.bin <name>.zigbee
```

| Model | Image type | Name | Default config |
|---|---|---|---|
| TS0001-QVMIYXUK (1-gang) | 47119 | tlc_switch-1.1.3-pk2-1gang | `qvmiyxuk;TS0001-QVMIYXUK;LC3i;SD2u;RD7;IA0i;M;` |
| TS0726-6AHHKWYH (2-gang) | 47120 | tlc_switch-1.1.3-pk2-2gang | `6ahhkwyh;TS0726-6AHHKWYH;LC3i;SD2u;RD7;IA0i;SC2u;RC0;M;` |
| TS0726-KQ3KQWJT (3-gang) | 47121 | tlc_switch-1.1.3-pk2-3gang | `kq3kqwjt;TS0726-KQ3KQWJT;LC3i;SD2u;RD7;IA0i;SC2u;RC0;SB4u;RB5;M;` |
| TS0726-UMDKR64X (4-gang) | 47122 | tlc_switch-1.1.3-pk2-4gang | `umdkr64x;TS0726-UMDKR64X;LC3i;SD2u;RD7;IA0i;SC2u;RC0;SB4u;RB5;SD4u;RC4;M;` |

`make_ota.py` needs Python with `click`. `make tests` (gcc and the packages in requirements.txt): 298 passed.

**Build date:** the firmware carries its build date (the Basic cluster's DateCode). A rebuild on the same day gives the
same images byte for byte; on another day, only that date differs.

Released images, SHA-256 (built 27 Dec 2026):

```
fb75d4adee8c1781403e74fec7fe41c81f95f1e3161d23d17ca42420bb115b7f  tlc_switch-1.1.3-pk2-1gang.zigbee
2b898c28c604a53e9fd515c4d571b46f48953e18cb22938eb552cce97dba07a3  tlc_switch-1.1.3-pk2-2gang.zigbee
5ec6bc1ab7b2f86a60a8d2748fe511d988e661d67418f082b27bc59b8f0ba98b  tlc_switch-1.1.3-pk2-3gang.zigbee
7f9ae2c7854b4b1531b54c384c96de3a01330f354303b08e8d51b9f86a362865  tlc_switch-1.1.3-pk2-4gang.zigbee
```

Zigbee2MQTT finds them through the `ota` branch's `index.json` (see its README).

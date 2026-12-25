# Firmware 1.1.3-pk1

The exact source of the firmware that runs on 13 Tuya M8 wall switches since 25 Dec 2026: romasku's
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

## Build

Telink toolchain and SDK 3.7.2.0, once, from the top folder (Linux x86-64):

```sh
make telink/tools/all
```

Then, in `src/telink`, for each model:

```sh
make clean
make build VERSION_STR=1.1.3-pk1 FILE_VERSION=0x11033020 DEVICE_TYPE=router \
  CONFIG_STR='<default config>' IMAGE_TYPE=<image type> BIN_FILE=<name>.bin
python3 make_ota.py create-ota --manufacturer-id 4417 --image-type <image type> <name>.bin <name>.zigbee
```

| Model | Image type | Name | Default config |
|---|---|---|---|
| TS0001-QVMIYXUK (1-gang) | 47119 | tlc_switch-1.1.3-pk1-1gang | `qvmiyxuk;TS0001-QVMIYXUK;LC3i;SD2u;RD7;IA0i;M;` |
| TS0726-6AHHKWYH (2-gang) | 47120 | tlc_switch-1.1.3-pk1-2gang | `6ahhkwyh;TS0726-6AHHKWYH;LC3i;SD2u;RD7;IA0i;SC2u;RC0;M;` |
| TS0726-KQ3KQWJT (3-gang) | 47121 | tlc_switch-1.1.3-pk1-3gang | `kq3kqwjt;TS0726-KQ3KQWJT;LC3i;SD2u;RD7;IA0i;SC2u;RC0;SB4u;RB5;M;` |
| TS0726-UMDKR64X (4-gang) | 47122 | tlc_switch-1.1.3-pk1-4gang | `umdkr64x;TS0726-UMDKR64X;LC3i;SD2u;RD7;IA0i;SC2u;RC0;SB4u;RB5;SD4u;RC4;M;` |

`make_ota.py` needs Python with `click`.

**Build date:** the firmware carries its build date (the Basic cluster's DateCode). A rebuild on the same day gives the
same images byte for byte; on another day, only that date differs.

Released images, SHA-256:

```
819f4c0440eef6e4d2b038e5623ddcca76312613355fcd5f9b45d22ae1e73f8e  tlc_switch-1.1.3-pk1-1gang.zigbee
7491d1781b0eb88971f937251c77774f5070d2134affce6fc051b6e8c9e91136  tlc_switch-1.1.3-pk1-2gang.zigbee
7e916d3aaddc01f690e6ab6cc6ba8da6e7eefc52f554251a8861d8a009fbe98c  tlc_switch-1.1.3-pk1-3gang.zigbee
4c5ade5502a43dc1c25ba7f9a6760a6f1496b279471e32a2bbdeabbe5e23d991  tlc_switch-1.1.3-pk1-4gang.zigbee
```

# Firmware index for my M8 wall switches

`index.json` lists the current firmware for my Tuya M8 wall switches (romasku's tuya-zigbee-switch with my changes),
in the format Zigbee2MQTT reads. Zigbee2MQTT uses it as its OTA override index:

```yaml
ota:
  zigbee_ota_override_index_location: https://raw.githubusercontent.com/pkhodak/tuya-zigbee-switch/ota/index.json
```

An entry only matches a switch that already runs this firmware: same image type (47119 1-gang, 47120 2-gang, 47121
3-gang, 47122 4-gang), manufacturer code 4417, model ID (`TS0001-QVMIYXUK`, `TS0726-6AHHKWYH`, `TS0726-KQ3KQWJT`,
`TS0726-UMDKR64X`) and manufacturer name. Zigbee2MQTT offers it when its `fileVersion` is higher than the switch's.
Stock Tuya switches report another image type and never match.

The images themselves are release assets (`releases/download/<tag>/...`); the source of each build is the branch named
in the release (`RELEASE-<version>.md` there has the build steps and checksums).

## A new build

1. Build the four images (see the release notes on the firmware branch) with a higher `FILE_VERSION`.
2. Make a release with the four `.zigbee` files: `gh release create v<version> --target firmware-<version> ...`.
3. Update `index.json` here: `fileName`, `fileVersion`, `fileSize`, `url` and `sha512` per image, then push.

Zigbee2MQTT notices the new index at its next update check (`ota.update_check_interval`, a day by default) and Home
Assistant shows the update on each switch.

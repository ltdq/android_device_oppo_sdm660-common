#!/vendor/bin/sh
# SPDX-License-Identifier: Apache-2.0

# Use the carrier profiles from the installed modem firmware. The version
# marker is updated last so that an interrupted copy is retried on boot.
fw=/vendor/firmware_mnt
profiles=$fw/image/modem_pr/mcfg/configs
dest=/data/vendor/modem_config

[ -d "$profiles/mcfg_hw" ] && [ -d "$profiles/mcfg_sw" ] || exit 1
if [ -f "$dest/ver_info.txt" ] && cmp -s "$fw/verinfo/ver_info.txt" "$dest/ver_info.txt"; then
    exit 0
fi

chmod -R u+w "$dest" || exit 1
cp -R "$profiles/mcfg_hw" "$profiles/mcfg_sw" "$dest/" || exit 1
cp "$fw/verinfo/ver_info.txt" "$dest/ver_info.txt"

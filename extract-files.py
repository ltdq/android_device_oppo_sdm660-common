#!/usr/bin/env -S PYTHONPATH=../../../tools/extract-utils python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

from pathlib import Path

from extract_utils.fixups_blob import (
    blob_fixup,
    blob_fixups_user_type,
)
from extract_utils.fixups_lib import lib_fixups
from extract_utils.main import (
    ExtractUtils,
    ExtractUtilsModule,
)

namespace_imports = [
    'vendor/qcom/opensource/dataservices',
    'hardware/qcom/sm7250/gps',
    'hardware/qcom-caf/sdm660',
    'hardware/qcom-caf/wlan',
    'device/oppo/sdm660-common',
]


def patch_fields(file_path, patches):
    path = Path(file_path)
    data = bytearray(path.read_bytes())
    for offset, original, fixed in patches:
        before, after = bytes.fromhex(original), bytes.fromhex(fixed)
        field = data[offset:offset + len(before)]
        if len(before) != len(after) or field not in (before, after):
            raise ValueError(f'Unexpected binary layout in {path.name} at {offset:#x}')
        data[offset:offset + len(after)] = after
    path.write_bytes(data)


def fixup_dms_slot_request(_ctx, _file, file_path, **_kwargs):
    # The modem expects an explicit slot TLV for DMS Get Device Serial Numbers.
    # Use the existing single-byte request descriptor (index 85).
    patch_fields(file_path, (
        (0xb714, '11000000', '55000400'),
    ))


def fixup_ril_identity_request(_ctx, _file, file_path, **_kwargs):
    # DMS 0x25 takes the one-based QCRIL instance as its request byte.
    # In qcril_qmi_nas_dms_request_device_identity, reuse the dead spill
    # of the memset return at sp+0x168. Keep the original synchronous call.
    patch_fields(file_path, (
        (0xfc50a8,
         'eb7701b9957435948b008052e0b700f9e0030b2a4d7f3594'
         'a1048052e2031faa06a68e52e3c741b9e4bf40f9e57741b9',
         '967435942534eb9708040011e8a30539800080524d7f3594'
         'a1048052e2a3059106a68e5223008052e4bf40f9052e8052'),
    ))


def fixup_wlan_mac_order(_ctx, _file, file_path, **_kwargs):
    # DMS 0x5c returns the WLAN address least significant byte first.
    # Reverse the two validated chunks and store the halfword before the word.
    patch_fields(file_path, (
        (0x13594,
         'ea2340b9eb4b40798800009008812d912900805281ffffd00981083902850891'
         '0895089121400c91800080524a0000b90b010079',
         'ea2340b9eb4b4079880000904a09c05a2900805281ffffd00901363902053691'
         '6b05c05a21400c91800080524b0000794a2000b8'),
    ))


blob_fixups: blob_fixups_user_type = {
    'vendor/lib64/libwvhidl.so': blob_fixup()
        .add_needed('libcrypto_shim.so'),
    (
        'vendor/lib64/android.frameworks.fingerprintservice@1.0.so',
        'vendor/lib64/vendor.oppo.hardware.commondcs@1.0.so',
    ): blob_fixup()
        .remove_needed('libhidltransport.so')
        .remove_needed('libhwbinder.so')
        .add_needed('libhidlbase_shim.so'),
    'vendor/lib64/libqmiservices.so': blob_fixup()
        .call(fixup_dms_slot_request, need_tmp_dir=False),
    'vendor/lib64/libril-qc-hal-qmi.so': blob_fixup()
        .call(fixup_ril_identity_request, need_tmp_dir=False),
    'vendor/bin/cnss-daemon': blob_fixup()
        .call(fixup_wlan_mac_order, need_tmp_dir=False),
}  # fmt: skip

module = ExtractUtilsModule(
    'sdm660-common',
    'oppo',
    blob_fixups=blob_fixups,
    lib_fixups=lib_fixups,
    namespace_imports=namespace_imports,
)

if __name__ == '__main__':
    utils = ExtractUtils.device(module)
    utils.run()

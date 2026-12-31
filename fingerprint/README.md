# R11 and R11s fingerprint service

The vendor process registers one AIDL V5 instance. The kernel selects a sensor
from the board straps and exposes its ID via `/proc/fp_id`.

| Device | ID | Trusted application | Event source |
| --- | --- | --- | --- |
| R11 | F_1140 | a_fp | FPC sysfs IRQ and uinput Home |
| R11 | F_1260 | b_fp | FPC sysfs IRQ and uinput Home |
| R11s | F_1022, F_1023 | a_fp | FPC sysfs IRQ |
| R11s | F_1270 | b_fp | FPC sysfs IRQ |
| R11s | G_3268 | a_goodix | Goodix netlink |
| R11s | G_5288 | b_goodix | Goodix netlink |

The service and both sensor clients build from this directory. The device
trees supply the signed trusted applications. The common vendor tree supplies
`libQSEEComAPI` and the QSEE file listener. The secure world owns matching,
template contents and token signing. Keep the sensor strength at CONVENIENCE.
Only FPC advertises interaction detection, which performs a capture without
matching or changing lockout state.

## Device checks

1. Confirm that the ID agrees with the reported Home or rear sensor. Check
   that a cold boot registers the default service once and leaves no restart
   loop. Test Home on R11 before adding a fingerprint.
2. Exercise enrollment, cancellation, timeout and duplicate enrollment.
   Enumerate the templates, reboot and unlock. Verify that the first touch
   after cancellation belongs to the new operation.
3. Switch users and check that each sees only their own templates. Delete a
   single template, then all templates, and check persistence after reboot.
4. Test failed attempts, timed lockout, recovery using the device credential,
   and suspend/resume during authentication. On R11 also check Home release
   and screen-off touch rejection. On Goodix check wakeup after long idle.

Collect the sensor ID, failing operation, HAL log tag and status code.
Keep tokens, template data and shared memory contents out of logs.

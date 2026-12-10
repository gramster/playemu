/* K66 USB MIDI loopback fixture linked against Moth's tested SDK. */
/* SPDX-License-Identifier: MIT */
#include "play_hal.h"
#include "hal_usb_midi.h"

int main(void)
{
    for (;;) {
        midi_msg_t msg;
        hal_usb_poll();
        while (hal_usb_midi_poll_msg(&msg)) {
            hal_usb_midi_send_msg(&msg);
        }
    }
}

/* Bridge the emulator's raw USB MIDI event pipe to macOS virtual MIDI ports. */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <CoreMIDI/CoreMIDI.h>
#include <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t running = 1;
static int to_guest = -1;
static MIDIEndpointRef from_guest_port;
static uint8_t status_byte, data_bytes[2], data_count, data_needed;
static uint8_t sysex_bytes[3], sysex_count;
static int sysex_active;

static void stop_bridge(int signo)
{
    (void)signo;
    running = 0;
}

static void send_event(uint8_t cin, uint8_t a, uint8_t b, uint8_t c)
{
    uint8_t packet[4] = {cin, a, b, c};
    if (write(to_guest, packet, sizeof(packet)) != sizeof(packet)) {
        /* A full pipe drops this event; the MIDI callback must not block. */
    }
}

static void midi_byte(uint8_t b)
{
    if (b >= 0xf8) {
        send_event(0x0f, b, 0, 0);
        return;
    }
    if (b == 0xf0) {
        status_byte = 0;
        data_needed = 0;
        sysex_active = 1;
        sysex_count = 0;
    }
    if (sysex_active) {
        if (b == 0xf7 || b < 0x80 || b == 0xf0) {
            sysex_bytes[sysex_count++] = b;
            if (b == 0xf7) {
                send_event(4 + sysex_count, sysex_bytes[0],
                           sysex_count > 1 ? sysex_bytes[1] : 0,
                           sysex_count > 2 ? sysex_bytes[2] : 0);
                sysex_active = 0;
                sysex_count = 0;
            } else if (sysex_count == 3) {
                send_event(4, sysex_bytes[0], sysex_bytes[1], sysex_bytes[2]);
                sysex_count = 0;
            }
            return;
        }
        sysex_active = 0;
        sysex_count = 0;
    }
    if (b & 0x80) {
        status_byte = b;
        data_count = 0;
        if (b < 0xf0) {
            data_needed = (b & 0xf0) == 0xc0 || (b & 0xf0) == 0xd0 ? 1 : 2;
        } else {
            data_needed = b == 0xf2 ? 2 : b == 0xf1 || b == 0xf3 ? 1 : 0;
            if (!data_needed && b == 0xf6) send_event(5, b, 0, 0);
        }
        return;
    }
    if (!data_needed || data_count >= sizeof(data_bytes)) return;
    data_bytes[data_count++] = b;
    if (data_count == data_needed) {
        uint8_t cin = status_byte < 0xf0 ? status_byte >> 4 :
                      data_needed == 1 ? 2 : 3;
        send_event(cin, status_byte, data_bytes[0],
                   data_needed == 2 ? data_bytes[1] : 0);
        data_count = 0;
        if (status_byte >= 0xf0) data_needed = 0;
    }
}

static void receive_host_midi(const MIDIPacketList *list, void *context,
                              void *source)
{
    const MIDIPacket *packet = &list->packet[0];
    (void)context;
    (void)source;
    for (UInt32 i = 0; i < list->numPackets; i++) {
        for (UInt16 j = 0; j < packet->length; j++) {
            midi_byte(packet->data[j]);
        }
        packet = MIDIPacketNext(packet);
    }
}

static void publish_event(const uint8_t *event)
{
    static const uint8_t length[16] = {
        0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1,
    };
    uint8_t n = length[event[0] & 15];
    uint8_t storage[sizeof(MIDIPacketList) + 16];
    MIDIPacketList *list = (MIDIPacketList *)storage;
    MIDIPacket *packet;
    if (!n) return;
    packet = MIDIPacketListInit(list);
    packet = MIDIPacketListAdd(list, sizeof(storage), packet, 0, n, event + 1);
    if (packet) MIDIReceived(from_guest_port, list);
}

int main(int argc, char **argv)
{
    MIDIClientRef client = 0;
    MIDIEndpointRef to_guest_port = 0;
    OSStatus midi_status;
    char path[1024];
    int from_guest;
    uint8_t pending[4];
    size_t have = 0;
    if (argc != 3) {
        fprintf(stderr, "usage: %s <pipe-prefix> <port-name>\n", argv[0]);
        return 2;
    }
    if (snprintf(path, sizeof(path), "%s.in", argv[1]) >= (int)sizeof(path)) return 2;
    to_guest = open(path, O_RDWR | O_NONBLOCK);
    if (snprintf(path, sizeof(path), "%s.out", argv[1]) >= (int)sizeof(path)) return 2;
    from_guest = open(path, O_RDWR | O_NONBLOCK);
    if (to_guest < 0 || from_guest < 0) {
        perror("open MIDI pipe");
        return 1;
    }
    CFStringRef name = CFStringCreateWithCString(NULL, argv[2],
                                                 kCFStringEncodingUTF8);
    if (!name) return 1;
    midi_status = MIDIClientCreate(name, NULL, NULL, &client);
    if (midi_status != noErr) {
        fprintf(stderr, "MIDIClientCreate failed: %d\n", (int)midi_status);
        return 1;
    }
    midi_status = MIDIDestinationCreate(client, name, receive_host_midi,
                                        NULL, &to_guest_port);
    if (midi_status == noErr) {
        midi_status = MIDISourceCreate(client, name, &from_guest_port);
    }
    if (midi_status != noErr) {
        fprintf(stderr, "CoreMIDI port creation failed: %d\n",
                (int)midi_status);
        return 1;
    }
    fprintf(stderr, "CoreMIDI virtual input/output ready: %s\n", argv[2]);
    signal(SIGINT, stop_bridge);
    signal(SIGTERM, stop_bridge);
    while (running) {
        struct pollfd pfd = {from_guest, POLLIN, 0};
        if (poll(&pfd, 1, 100) <= 0) continue;
        if (pfd.revents & POLLIN) {
            ssize_t n = read(from_guest, pending + have, sizeof(pending) - have);
            if (n > 0) {
                have += n;
                if (have == sizeof(pending)) {
                    publish_event(pending);
                    have = 0;
                }
            }
        }
    }
    MIDIEndpointDispose(to_guest_port);
    MIDIEndpointDispose(from_guest_port);
    MIDIClientDispose(client);
    CFRelease(name);
    close(to_guest);
    close(from_guest);
    return 0;
}

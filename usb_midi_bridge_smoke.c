/* End-to-end CoreMIDI virtual port and QEMU pipe smoke check. */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <CoreMIDI/CoreMIDI.h>
#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static volatile uint8_t received[8];
static volatile int received_count;

static void on_midi(const MIDIPacketList *list, void *context, void *source)
{
    const MIDIPacket *packet = &list->packet[0];
    (void)context;
    (void)source;
    for (UInt32 i = 0; i < list->numPackets; i++) {
        for (UInt16 j = 0; j < packet->length &&
                           received_count < (int)sizeof(received); j++) {
            received[received_count++] = packet->data[j];
        }
        packet = MIDIPacketNext(packet);
    }
}

static MIDIEndpointRef find_port(CFStringRef name, int source)
{
    ItemCount count = source ? MIDIGetNumberOfSources() :
                               MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < count; i++) {
        MIDIEndpointRef port = source ? MIDIGetSource(i) : MIDIGetDestination(i);
        CFStringRef port_name = NULL;
        if (MIDIObjectGetStringProperty(port, kMIDIPropertyName,
                                        &port_name) == noErr) {
            int match = CFStringCompare(port_name, name, 0) == kCFCompareEqualTo;
            CFRelease(port_name);
            if (match) return port;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    MIDIClientRef client;
    MIDIPortRef input, output;
    MIDIEndpointRef source = 0, destination = 0;
    CFStringRef port_name;
    char path[1024];
    int incoming, outgoing;
    uint8_t packet[4] = {0}, storage[sizeof(MIDIPacketList) + 16];
    MIDIPacketList *list = (MIDIPacketList *)storage;
    MIDIPacket *item;
    const uint8_t note[3] = {0x90, 0x3c, 0x64};
    const uint8_t sysex[5] = {0xf0, 1, 2, 3, 0xf7};
    if (argc != 3) return 2;
    port_name = CFStringCreateWithCString(NULL, argv[2], kCFStringEncodingUTF8);
    if (MIDIClientCreate(CFSTR("Play CE bridge smoke"), NULL, NULL,
                         &client) != noErr ||
        MIDIInputPortCreate(client, CFSTR("test input"), on_midi, NULL,
                            &input) != noErr ||
        MIDIOutputPortCreate(client, CFSTR("test output"), &output) != noErr) {
        fprintf(stderr, "could not create CoreMIDI test client\n");
        return 1;
    }
    for (int i = 0; i < 50 && (!source || !destination); i++) {
        source = find_port(port_name, 1);
        destination = find_port(port_name, 0);
        usleep(100000);
    }
    if (!source || !destination || MIDIPortConnectSource(input, source,
                                                         NULL) != noErr) {
        fprintf(stderr, "bridge ports not visible\n");
        return 1;
    }
    snprintf(path, sizeof(path), "%s.in", argv[1]);
    incoming = open(path, O_RDWR | O_NONBLOCK);
    snprintf(path, sizeof(path), "%s.out", argv[1]);
    outgoing = open(path, O_RDWR | O_NONBLOCK);
    if (incoming < 0 || outgoing < 0) return 1;
    item = MIDIPacketListInit(list);
    if (!MIDIPacketListAdd(list, sizeof(storage), item, 0,
                           sizeof(note), note) ||
        MIDISend(output, destination, list) != noErr) return 1;
    for (int i = 0; i < 50; i++) {
        if (read(incoming, packet, 4) == 4) break;
        usleep(100000);
    }
    if (memcmp(packet, (uint8_t[]){9, 0x90, 0x3c, 0x64}, 4)) {
        fprintf(stderr, "CoreMIDI to USB packet mismatch\n");
        return 1;
    }
    packet[1] = 0x80;
    packet[3] = 0;
    if (write(outgoing, packet, 4) != 4) return 1;
    for (int i = 0; i < 50 && received_count < 3; i++) usleep(100000);
    if (received_count != 3 || received[0] != 0x80 ||
        received[1] != 0x3c || received[2] != 0) {
        fprintf(stderr, "USB packet to CoreMIDI mismatch\n");
        return 1;
    }
    received_count = 0;
    item = MIDIPacketListInit(list);
    if (!MIDIPacketListAdd(list, sizeof(storage), item, 0,
                           sizeof(sysex), sysex) ||
        MIDISend(output, destination, list) != noErr) return 1;
    for (int i = 0; i < 50; i++) {
        if (read(incoming, packet, 4) == 4) break;
        usleep(100000);
    }
    if (memcmp(packet, (uint8_t[]){4, 0xf0, 1, 2}, 4)) return 1;
    for (int i = 0; i < 50; i++) {
        if (read(incoming, packet, 4) == 4) break;
        usleep(100000);
    }
    if (memcmp(packet, (uint8_t[]){6, 3, 0xf7, 0}, 4)) return 1;
    const uint8_t sysex_events[8] = {4, 0xf0, 1, 2, 6, 3, 0xf7, 0};
    if (write(outgoing, sysex_events, 8) != 8) return 1;
    for (int i = 0; i < 50 && received_count < 5; i++) usleep(100000);
    if (received_count != 5 ||
        memcmp((const void *)received, sysex, 5) != 0) {
        fprintf(stderr, "SysEx round trip mismatch\n");
        return 1;
    }
    puts("CoreMIDI ports exchanged notes and SysEx with USB pipes");
    close(incoming);
    close(outgoing);
    MIDIPortDispose(input);
    MIDIPortDispose(output);
    MIDIClientDispose(client);
    CFRelease(port_name);
    return 0;
}

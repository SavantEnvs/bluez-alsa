/* BLE-MIDI packet decoder (src/shared/bluetooth-midi.c).
 * The input is a sequence of GATT write packets, each prefixed with a
 * one-byte length. Like src/midi.c, every packet is fed to ble_midi_decode()
 * repeatedly until it returns 0 (no more messages) or -1 (bad packet); the
 * decoder state (running status, sysex reassembly, timestamps) persists
 * across packets of the same input and is freed at the end. */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "shared/bluetooth-midi.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	struct ble_midi_dec dec;
	ble_midi_decode_init(&dec);
	while (size > 0) {
		size_t n = data[0];
		data++, size--;
		if (n > size)
			n = size;
		/* exact-size heap copy so ASan sees overreads past the packet */
		uint8_t *pkt = malloc(n ? n : 1);
		memcpy(pkt, data, n);
		while (ble_midi_decode(&dec, pkt, n) == 1)
			continue;
		free(pkt);
		data += n, size -= n;
	}
	ble_midi_decode_free(&dec);
	return 0;
}

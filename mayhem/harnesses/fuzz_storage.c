/* Per-device persistent storage (src/storage.c): the GKeyFile that bluealsad
 * keeps per Bluetooth address under its state directory, holding the client
 * delays, soft-volume flag, volume and mute lists of each PCM. Driven as in
 * test/test-ba.c's test_storage: the input (after the first byte) is written
 * as the device's storage file, then ba_device_new() loads it and creating a
 * transport syncs it into the transport's PCMs (storage_pcm_data_sync()).
 * Destroying the transport and the device writes the state back
 * (storage_pcm_data_update(), storage_device_save()). The first byte picks
 * the transport: A2DP sink, A2DP source, HFP-AG or HSP-AG.
 *
 * Storage lives in a private mkdtemp() directory under $TMPDIR; the storage
 * module is re-initialized for every input so no cached key file carries
 * over. D-Bus and RFCOMM hooks are stubbed as in test/test-io.c. */
#if HAVE_CONFIG_H
# include <config.h>
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <bluetooth/bluetooth.h>
#include <glib.h>

#include "a2dp.h"
#include "a2dp-sbc.h"
#include "ba-adapter.h"
#include "ba-config.h"
#include "ba-device.h"
#include "ba-rfcomm.h"
#include "ba-transport.h"
#include "ba-transport-pcm.h"
#include "bluealsa-dbus.h"
#include "bluez.h"
#include "error.h"
#include "shared/bluetooth-a2dp.h"
#include "storage.h"

error_code_t bluealsa_dbus_pcm_register(struct ba_transport_pcm * pcm) { (void)pcm; return ERROR_CODE_OK; }
void bluealsa_dbus_pcm_update(struct ba_transport_pcm * pcm, unsigned int mask) { (void)pcm; (void)mask; }
void bluealsa_dbus_pcm_unregister(struct ba_transport_pcm * pcm) { (void)pcm; }
struct ba_rfcomm * ba_rfcomm_new(struct ba_transport * sco, int fd) { (void)sco; (void)fd; return NULL; }
void ba_rfcomm_destroy(struct ba_rfcomm * r) { (void)r; }
int ba_rfcomm_send_signal(struct ba_rfcomm * r, enum ba_rfcomm_signal sig) { (void)r; (void)sig; return 0; }
bool bluez_a2dp_set_configuration(const char * current_dbus_sep_path,
		const struct a2dp_sep_config * sep, const void * configuration, GError ** error) {
	(void)current_dbus_sep_path; (void)sep; (void)configuration; (void)error;
	return false;
}

static const a2dp_sbc_t config_sbc_44100_stereo = {
	.sampling_freq = SBC_SAMPLING_FREQ_44100,
	.channel_mode = SBC_CHANNEL_MODE_STEREO,
	.block_length = SBC_BLOCK_LENGTH_16,
	.subbands = SBC_SUBBANDS_8,
	.allocation_method = SBC_ALLOCATION_LOUDNESS,
	.min_bitpool = SBC_MIN_BITPOOL,
	.max_bitpool = SBC_MAX_BITPOOL,
};

static struct ba_adapter *adapter = NULL;
static char root[256];
static char path[300];

int LLVMFuzzerInitialize(int *argc, char ***argv) {
	(void)argc, (void)argv;
	const char *tmp = getenv("TMPDIR");
	snprintf(root, sizeof(root), "%s/bluealsa-storage-XXXXXX", tmp != NULL && *tmp ? tmp : "/tmp");
	if (mkdtemp(root) == NULL)
		abort();
	snprintf(path, sizeof(path), "%s/01:02:03:04:05:06", root);
	adapter = ba_adapter_new(0);
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size < 1)
		return -1;
	const unsigned int kind = data[0] % 4;
	data++, size--;

	FILE *f = fopen(path, "w");
	if (f == NULL)
		return 0;
	fwrite(data, 1, size, f);
	fclose(f);

	storage_init(root);

	bdaddr_t addr;
	str2ba("01:02:03:04:05:06", &addr);
	struct ba_device *d = ba_device_new(adapter, &addr);

	struct ba_transport *t = NULL;
	switch (kind) {
	case 0:
		t = ba_transport_new_a2dp(d, BA_TRANSPORT_PROFILE_A2DP_SINK, ":fuzz",
				"/path/sbc", &a2dp_sbc_sink, &config_sbc_44100_stereo);
		break;
	case 1:
		t = ba_transport_new_a2dp(d, BA_TRANSPORT_PROFILE_A2DP_SOURCE, ":fuzz",
				"/path/sbc", &a2dp_sbc_source, &config_sbc_44100_stereo);
		break;
	case 2:
		t = ba_transport_new_sco(d, BA_TRANSPORT_PROFILE_HFP_AG, ":fuzz", "/sco", -1);
		break;
	case 3:
		t = ba_transport_new_sco(d, BA_TRANSPORT_PROFILE_HSP_AG, ":fuzz", "/sco", -1);
		break;
	}

	if (t != NULL) {
		/* not acquired: release must not reach BlueZ over D-Bus */
		free(t->bluez_dbus_owner);
		t->bluez_dbus_owner = NULL;
		ba_transport_destroy(t);
	}
	ba_device_unref(d);

	storage_destroy();
	unlink(path);
	return 0;
}

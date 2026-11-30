/* A2DP SBC sink: RTP media packets from the remote source, decoded by the
 * transport IO thread a2dp_sbc_dec_thread() (src/a2dp-sbc.c, src/rtp.c,
 * src/io.c), set up the way test/test-io.c sets it up: an A2DP sink
 * transport with an SBC 44.1 kHz stereo configuration whose BT socket is one
 * end of a SOCK_SEQPACKET socketpair. The fuzz input is a sequence of
 * packets, each prefixed with a 2-byte little-endian length, written to the
 * other end; the harness then closes its end. The decoder thread exits on
 * that EOF (its cleanup moves the PCM to STOPPING), which the harness waits
 * for, then destroys the transport. Decoded PCM goes to a non-blocking
 * socketpair nobody reads (io_pcm_write() drops it on EAGAIN).
 *
 * D-Bus, storage and RFCOMM hooks are stubbed as in test-io.c. The release
 * hook skips BlueZ's D-Bus "Release" call (no bus) and only closes the BT
 * socket, which is what transport_release_bt_media() does after that call. */
#if HAVE_CONFIG_H
# include <config.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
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

void *a2dp_sbc_dec_thread(struct ba_transport_pcm *t_pcm);

/* stubs, as in test/test-io.c */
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
int storage_device_load(const struct ba_device * d) { (void)d; return 0; }
int storage_device_save(const struct ba_device * d) { (void)d; return 0; }
int storage_pcm_data_sync(struct ba_transport_pcm * pcm) { (void)pcm; return 0; }
int storage_pcm_data_update(const struct ba_transport_pcm * pcm) { (void)pcm; return 0; }

static int fuzz_acquire(struct ba_transport *t) { (void)t; return 0; }
static int fuzz_release(struct ba_transport *t) {
	close(t->bt_fd);
	t->bt_fd = -1;
	return 0;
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

int LLVMFuzzerInitialize(int *argc, char ***argv) {
	(void)argc, (void)argv;
	struct sigaction sigact = { .sa_handler = SIG_IGN };
	sigaction(SIGPIPE, &sigact, NULL);
	adapter = ba_adapter_new(0);
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

	bdaddr_t addr = { { 1, 2, 3, 4, 5, 6 } };
	struct ba_device *d = ba_device_new(adapter, &addr);
	struct ba_transport *t = ba_transport_new_a2dp(d, BA_TRANSPORT_PROFILE_A2DP_SINK,
			":fuzz", "/path/sbc", &a2dp_sbc_sink, &config_sbc_44100_stereo);
	if (t == NULL) {
		ba_device_unref(d);
		return 0;
	}
	t->acquire = fuzz_acquire;
	t->release = fuzz_release;
	t->mtu_read = t->mtu_write = 1024;

	int bt_fds[2], pcm_fds[2];
	if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, bt_fds) != 0)
		goto out;
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, pcm_fds) != 0) {
		close(bt_fds[0]);
		close(bt_fds[1]);
		goto out;
	}
	t->bt_fd = bt_fds[0];
	struct ba_transport_pcm *pcm = &t->media.pcm;
	pcm->fd = pcm_fds[0];

	if (ba_transport_pcm_start(pcm, a2dp_sbc_dec_thread, "sbc") != 0) {
		close(bt_fds[1]);
		close(pcm_fds[1]);
		goto out;
	}

	while (size >= 2) {
		size_t n = data[0] | (data[1] << 8);
		data += 2, size -= 2;
		if (n > size)
			n = size;
		if (n == 0)
			continue; /* a zero-length SEQPACKET would read as EOF */
		if (write(bt_fds[1], data, n) == -1 && errno != EINTR)
			break;
		data += n, size -= n;
	}
	close(bt_fds[1]);

	/* the decoder thread stops on EOF; its cleanup sets the PCM to STOPPING */
	ba_transport_pcm_state_wait(pcm, BA_TRANSPORT_PCM_STATE_STOPPING);
	close(pcm_fds[1]);

out:
	ba_transport_destroy(t);
	ba_device_unref(d);
	return 0;
}

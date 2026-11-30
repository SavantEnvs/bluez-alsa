/* HFP/HSP service-level connection over RFCOMM (src/ba-rfcomm.c), driven by
 * the remote peer the same way test/test-rfcomm.c drives it: a SCO transport
 * is created on one end of a socketpair (which starts the RFCOMM thread) and
 * the fuzz input is what the peer sends on the other end. The first byte
 * selects our local role (HSP-AG, HSP-HS, HFP-AG, HFP-HF); the rest is the
 * peer's AT traffic. The peer then half-closes; the harness drains our
 * replies until the RFCOMM thread closes its socket on EOF, and destroys the
 * transport. Every input gets a fresh device, so no HFP state (features,
 * codecs, XAPL, battery) carries over between inputs.
 *
 * D-Bus, storage and BlueZ hooks are stubbed exactly as test-rfcomm.c does
 * (no bus in a fuzzing sandbox). The RFCOMM "link lost" quirk, which makes
 * the RFCOMM thread destroy the transport itself on disconnect, is turned
 * off right after creation so that the harness owns the teardown, as in
 * test-rfcomm.c which destroys the transport while the thread still runs. */
#if HAVE_CONFIG_H
# include <config.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>
#include <glib.h>

#include "a2dp.h"
#include "ba-adapter.h"
#include "ba-config.h"
#include "ba-device.h"
#include "ba-rfcomm.h"
#include "ba-transport.h"
#include "ba-transport-pcm.h"
#include "bluealsa-dbus.h"
#include "bluez.h"
#include "error.h"
#include "storage.h"

/* stubs, as in test/test-rfcomm.c */
int storage_device_load(const struct ba_device * d) { (void)d; return 0; }
int storage_device_save(const struct ba_device * d) { (void)d; return 0; }
int storage_pcm_data_sync(struct ba_transport_pcm * pcm) { (void)pcm; return 0; }
int storage_pcm_data_update(const struct ba_transport_pcm * pcm) { (void)pcm; return 0; }
error_code_t bluealsa_dbus_pcm_register(struct ba_transport_pcm * pcm) {
	pcm->ba_dbus_exported = true;
	return ERROR_CODE_OK;
}
void bluealsa_dbus_pcm_update(struct ba_transport_pcm * pcm, unsigned int mask) { (void)pcm; (void)mask; }
void bluealsa_dbus_pcm_unregister(struct ba_transport_pcm * pcm) { (void)pcm; }
error_code_t bluealsa_dbus_rfcomm_register(struct ba_rfcomm * r) { (void)r; return ERROR_CODE_OK; }
void bluealsa_dbus_rfcomm_update(struct ba_rfcomm * r, unsigned int mask) { (void)r; (void)mask; }
void bluealsa_dbus_rfcomm_unregister(struct ba_rfcomm * r) { (void)r; }
bool bluez_a2dp_set_configuration(const char * current_dbus_sep_path,
		const struct a2dp_sep_config * sep, const void * configuration, GError ** error) {
	(void)current_dbus_sep_path; (void)sep; (void)configuration; (void)error;
	return false;
}
void bluez_battery_provider_update(struct ba_device * device) { (void)device; }

static struct ba_adapter * adapter = NULL;

int LLVMFuzzerInitialize(int *argc, char ***argv) {
	(void)argc, (void)argv;
	struct sigaction sigact = { .sa_handler = SIG_IGN };
	sigaction(SIGPIPE, &sigact, NULL);
	adapter = ba_adapter_new(0);
	/* as tc_setup() in test-rfcomm.c: eSCO-capable adapter, so HFP codec
	 * negotiation (mSBC) is reachable; fixed XAPL identity */
	config.battery.available = true;
	config.battery.level = 80;
	config.hfp.xapl_vendor_id = 0xDEAD;
	config.hfp.xapl_product_id = 0xC0DE;
	config.hfp.xapl_sw_version = 0x1234;
	memset(adapter->hci.features, 0, sizeof(adapter->hci.features));
	adapter->hci.features[2] = LMP_TRSP_SCO;
	adapter->hci.features[3] = LMP_ESCO;
	return 0;
}

static const enum ba_transport_profile profiles[] = {
	BA_TRANSPORT_PROFILE_HSP_AG,
	BA_TRANSPORT_PROFILE_HSP_HS,
	BA_TRANSPORT_PROFILE_HFP_AG,
	BA_TRANSPORT_PROFILE_HFP_HF,
};

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size < 1)
		return -1;
	enum ba_transport_profile profile = profiles[data[0] % 4];
	data++, size--;

	int fds[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
		return 0;

	bdaddr_t addr = { { 1, 2, 3, 4, 5, 6 } };
	struct ba_device *d = ba_device_new(adapter, &addr);
	struct ba_transport *sco = ba_transport_new_sco(d, profile, ":fuzz", "/sco", fds[0]);
	if (sco == NULL) {
		close(fds[0]);
		close(fds[1]);
		ba_device_unref(d);
		return 0;
	}
	/* the RFCOMM thread checks the quirk only once it sees our EOF */
	sco->sco.rfcomm->link_lost_quirk = false;

	/* send the peer traffic, reading our replies meanwhile so neither side
	 * blocks on a full socket buffer; then half-close and read until the
	 * RFCOMM thread closes its end (it does so on EOF) */
	const int fd = fds[1];
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	bool wr_done = false;
	if (size == 0) {
		shutdown(fd, SHUT_WR);
		wr_done = true;
	}
	char buf[4096];
	for (;;) {
		struct pollfd pfd = { fd, POLLIN | (wr_done ? 0 : POLLOUT), 0 };
		if (poll(&pfd, 1, -1) == -1) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (!wr_done && (pfd.revents & POLLOUT)) {
			ssize_t n = write(fd, data, size);
			if (n > 0)
				data += n, size -= n;
			if (n == -1 && errno != EAGAIN) {
				shutdown(fd, SHUT_WR);
				wr_done = true;
			}
			if (size == 0) {
				shutdown(fd, SHUT_WR);
				wr_done = true;
			}
		}
		if (pfd.revents & (POLLIN | POLLHUP | POLLERR)) {
			ssize_t n = read(fd, buf, sizeof(buf));
			if (n == 0 || (n == -1 && errno != EAGAIN && errno != EINTR))
				break;
		}
	}

	ba_transport_destroy(sco);
	ba_device_unref(d);
	close(fd);
	return 0;
}

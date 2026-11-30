/* SCO mSBC stream decoder (src/codec-msbc.c + src/shared/h2.c), driven the
 * way src/sco-msbc.c and test/test-codec-msbc.c drive it: incoming eSCO
 * payload is appended to msbc.data in chunks and msbc_decode() is called
 * after each one; decoded PCM is drained. The first input byte selects the
 * eSCO packet size (1..64 bytes), the rest is the stream. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/param.h>

#include "codec-msbc.h"
#include "shared/ffb.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size < 1)
		return -1;
	size_t mtu = (data[0] & 0x3f) + 1;
	data++, size--;

	struct esco_msbc msbc = { .initialized = false };
	if (msbc_init(&msbc) != 0)
		return 0;

	while (size > 0) {
		size_t len = MIN(MIN(mtu, size), ffb_blen_in(&msbc.data));
		if (len == 0)
			break;
		memcpy(msbc.data.tail, data, len);
		ffb_seek(&msbc.data, len);
		data += len, size -= len;
		while (msbc_decode(&msbc) > 0)
			ffb_rewind(&msbc.pcm);
		ffb_rewind(&msbc.pcm);
	}

	msbc_finish(&msbc);
	return 0;
}

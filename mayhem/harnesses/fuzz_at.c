/* HFP/HSP AT command/response parser (src/shared/at.c), as driven by the
 * RFCOMM reader in src/ba-rfcomm.c: the peer's bytes are a NUL-terminated
 * string that may hold several AT messages; each parsed message's value is
 * also handed to the BIA/CIND/CMER/XAPL value parsers. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "shared/at.h"
#include "shared/bluetooth-hfp.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	char *buf = malloc(size + 1);
	memcpy(buf, data, size);
	buf[size] = '\0';

	const char *msg = buf;
	while (msg != NULL && *msg != '\0') {
		struct bt_at at;
		char *next = at_parse(msg, &at);
		if (next == NULL)
			break;
		if (at.value != NULL) {
			bool bia[__HFP_IND_MAX];
			enum hfp_ind cind[20];
			unsigned int cmer[5];
			uint16_t vendor, product, sw;
			uint8_t features;
			at_parse_set_bia(at.value, bia);
			at_parse_get_cind(at.value, cind);
			at_parse_set_cmer(at.value, cmer);
			at_parse_set_xapl(at.value, &vendor, &product, &sw, &features);
			char out[256];
			at_build(out, sizeof(out), at.type, at.command, at.value);
		}
		msg = next;
	}

	free(buf);
	return 0;
}

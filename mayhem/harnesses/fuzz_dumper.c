/* BlueALSA dump-file reader (src/dumper/dumper.c): the
 * "profile:codec[:hexconf]" header line, then length-prefixed hex packet
 * lines, read exactly as test/test-dumper.c and the dumper tooling do. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dumper/dumper.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size == 0)
		return -1; /* fmemopen() rejects a zero-size buffer */
	char *buf = malloc(size);
	memcpy(buf, data, size);
	FILE *f = fmemopen(buf, size, "r");
	if (f == NULL) {
		free(buf);
		return 0;
	}

	uint32_t profile, codec;
	uint8_t conf[256];
	size_t conf_size = sizeof(conf);
	if (ba_dumper_read_header(f, &profile, &codec, conf, &conf_size) != -1) {
		uint8_t pkt[1024];
		for (int i = 0; i < 4096; i++)
			if (ba_dumper_read(f, pkt, sizeof(pkt)) == -1)
				break;
	}

	fclose(f);
	free(buf);
	return 0;
}

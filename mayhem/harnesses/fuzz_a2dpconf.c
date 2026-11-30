/* utils/a2dpconf: decodes an A2DP codec capability blob given on the
 * command line as "<codec>:<hex>" and dumps every field (SBC, MPEG, AAC,
 * USAC, ATRAC, aptX, FastStream, LC3plus, LDAC, LHDC, Opus, vendor).
 * a2dpconf.c is compiled with -Dmain=a2dpconf_main; the input is the
 * CONFIG argument, run with --verbose --auto-detect so every dumper whose
 * blob size matches is exercised. */
#include <getopt.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int a2dpconf_main(int argc, char *argv[]);

int LLVMFuzzerInitialize(int *argc, char ***argv) {
	(void)argc, (void)argv;
	/* the tool prints the decoded fields; keep the fuzzer output quiet */
	if (freopen("/dev/null", "w", stdout) == NULL)
		return 0;
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	/* argv strings are NUL-terminated; an embedded NUL just ends the arg */
	char *arg = malloc(size + 1);
	memcpy(arg, data, size);
	arg[size] = '\0';
	char prog[] = "a2dpconf", verbose[] = "-v", detect[] = "-x", dashdash[] = "--";
	char *argv[] = { prog, verbose, detect, dashdash, arg, NULL };
	optind = 0;
	a2dpconf_main(5, argv);
	fflush(stdout);
	free(arg);
	return 0;
}

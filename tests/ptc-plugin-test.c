/**
 * ptc-plugin-test.c - backend plugin ABI validation test
 *
 * Expects PARTCLONE_PLUGIN_DIR to point at a directory containing the fake
 * modules built from ptc-plugin-fixture.c: one valid module and several
 * malformed ones.
 */

#include <stdio.h>
#include <string.h>

#include "libpartclone.h"

int
main(void)
{
    const char *const *names = ptc_backend_names();
    int found_valid = 0;
    int failures = 0;

    for (const char *const *p = names; p != NULL && *p != NULL; p++) {
        if (strcmp(*p, "fixture_valid") == 0)
            found_valid = 1;
        if (strcmp(*p, "fixture_badabi") == 0 ||
            strcmp(*p, "fixture_badsize") == 0 ||
            strcmp(*p, "fixture_nofn") == 0) {
            fprintf(stderr, "FAIL: malformed plugin '%s' was accepted\n", *p);
            failures++;
        }
    }

    if (!found_valid) {
        fprintf(stderr, "FAIL: valid plugin was not loaded\n");
        failures++;
    }
    if (!ptc_backend_available("fixture_valid")) {
        fprintf(stderr, "FAIL: valid plugin lookup failed\n");
        failures++;
    }
    if (ptc_backend_available("fixture_badabi")) {
        fprintf(stderr, "FAIL: wrong ABI version was accepted\n");
        failures++;
    }
    if (ptc_backend_available("fixture_badsize")) {
        fprintf(stderr, "FAIL: short descriptor was accepted\n");
        failures++;
    }
    if (ptc_backend_available("fixture_nofn")) {
        fprintf(stderr, "FAIL: plugin with a missing callback was accepted\n");
        failures++;
    }

    if (failures != 0)
        return 1;
    printf("ptc-plugin-test: all checks passed\n");
    return 0;
}

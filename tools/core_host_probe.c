#include "core_probe.h"
#include "iso.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "gamedata.h"

int main(int argc, char **argv)
{
    if (argc != 6) return 10;
    int result = smbita_core_probe(stdout, argv[1]);
    if (result) return result;
    ISOArchive *disc = iso_open(argv[1]);
    int index = iso_path_to_index(disc, argv[2]);
    unsigned size = (unsigned)strtoul(argv[3], NULL, 10);
    unsigned crc = (unsigned)strtoul(argv[4], NULL, 16);
    if (index < 0 || iso_entry_size(disc, index) != size ||
        iso_entry_count(disc) != atoi(argv[5]) || size > 1048576) return 11;
    unsigned char *data = malloc(size + 32);
    if (!data || iso_file_read_at(disc, index, 0, size + 32, data) != 0) return 12;
    for (unsigned i = size; i < size + 32; ++i)
        if (data[i]) return 14;
    if (iso_file_read_at(disc, -1, 0, 1, data) != -1) return 15;
    result = gd_crc32(0, data, size) == crc ? 0 : 13;
    free(data);
    iso_close(disc);
    printf("independent FST/path/size/content check: %s\n", result ? "FAILED" : "passed");
    return result;
}

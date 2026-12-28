#include "libdelta.h"
#include "delta_media_decoder.h"

int delta_main(unsigned drive)
{
    (void)drive;
    return dmd_server_run(DMD_KIND_SVG);
}

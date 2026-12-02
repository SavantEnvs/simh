/* altairz80_imd: the input is a hard-disk image attached read-only to the AltairZ80 HDSK drive
 * (altairz80_hdsk.c hdsk_attach). The input is named *.imd, so hdsk_attach parses it as an ImageDisk
 * image (sim_imd.c diskOpenEx: header, comment block, per-track mode/cylinder/head/sector maps,
 * compressed and raw sector records), derives the geometry and disk parameter block from it, and
 * the disk is then booted under the run limit (sectRead on every sector the boot code asks for). */
#define FUZZ_MODE FUZZ_FILE
#define FUZZ_INFILE "fuzzinput.imd"   /* hdsk_attach: is_imd() goes by the ".IMD" extension */
#define FUZZ_SCRIPT \
  "attach -r hdsk0 %1\n" \
  "show hdsk0\n" \
  "boot hdsk0\n"

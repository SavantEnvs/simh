/* pdp11_disk: the input is a disk image attached read-only to an MSCP (RQDX3) drive -- sim_disk.c
 * sim_disk_attach_ex: VHD header/footer/BAT parsing, the SIMH disk footer, the ODS-1/ODS-2/Ultrix/
 * ISO9660/RSTS/RT-11 file-system size sniffers and autosizing -- then booted under a run limit. */
#define FUZZ_MODE FUZZ_FILE
#define FUZZ_NO_SAVE 1      /* upstream SAVE trips UBSan on this simulator (get_rval, scp.c:9925:
                               misaligned t_value load on a VBRDATA register), so only the register image is restored */
#define FUZZ_SCRIPT \
  "set rq enabled\n" \
  "attach -rq rq0 %1\n" \
  "show rq0\n" \
  "boot rq0\n"

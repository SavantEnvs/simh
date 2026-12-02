/* pdp11_load: the input is a PDP-11 absolute loader paper tape image (pdp11_sys.c sim_load), loaded
 * and executed on an 11/70 (pdp11_cpu.c, pdp11_fp.c, MMU, Unibus devices) under a run limit. */
#define FUZZ_MODE FUZZ_FILE
#define FUZZ_NO_SAVE 1      /* upstream SAVE trips UBSan on this simulator (get_rval, scp.c:9925:
                               misaligned t_value load on a VBRDATA register), so only the register image is restored */
#define FUZZ_SCRIPT \
  "set cpu 11/70\n" \
  "load %1\n" \
  "go\n"

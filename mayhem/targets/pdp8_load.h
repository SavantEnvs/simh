/* pdp8_load: the input is a PDP-8 program image (RIM / BIN paper-tape loader formats, detected by
 * pdp8_sys.c sim_load), loaded and then executed with the FPP-12 floating point processor enabled
 * (pdp8_cpu.c, pdp8_fpp.c, the IOT devices) under a fixed instruction run limit. */
#define FUZZ_MODE FUZZ_FILE
#define FUZZ_SCRIPT \
  "set fpp enabled\n" \
  "set cpu 32k\n" \
  "set cpu eae\n" \
  "load %1\n" \
  "run 200\n"

/* pdp8_restore: the input is a SIMH SAVE file restored into the PDP-8 simulator (scp.c sim_rest: the
 * version/name header, per-device register and unit records, memory blocks, capacity changes, and the
 * device's own post-restore hooks), then the restored machine is run under the instruction limit.
 * RESTORE -D skips the detach/re-attach step, so file names inside the save file are never opened.
 * simh_fuzz.c puts the start-up state back (RESTORE of a SAVE taken at init) before each input. */
#define FUZZ_MODE FUZZ_FILE
#define FUZZ_SCRIPT \
  "restore -d %1\n" \
  "set runlimit " FUZZ_RUNLIMIT " instructions\n" \
  "show cpu\n" \
  "go\n"

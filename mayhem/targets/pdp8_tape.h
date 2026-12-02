/* pdp8_tape: the input is a magnetic tape container attached read-only to the TM8E (sim_tape.c
 * sim_tape_attach_ex: record-structure scan of SIMH/E11/TPC/P7B/AWS/TAR images, and the ANSI/FIXED/
 * DOS11 tape builders reading the input as a host file). The first byte picks the format (%2). */
#define FUZZ_MODE FUZZ_FILE
#define FUZZ_FMTS "SIMH;E11;TPC;P7B;AWS;TAR;ANSI-VMS;ANSI-RT11;FIXED;DOS11"
#define FUZZ_SCRIPT \
  "set td disabled\n" \
  "set mt enabled\n" \
  "attach -rq -f mt0 %2 %1\n" \
  "show mt0\n" \
  "detach mt0\n"

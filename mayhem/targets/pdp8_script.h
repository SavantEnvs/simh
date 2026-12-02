/* pdp8_script: the input is an SCP command script run against the PDP-8 simulator: scp.c's command
 * parser, expression evaluation, EXAMINE/DEPOSIT (pdp8_sys.c parse_sym/fprint_sym), SHOW, DIR
 * (sprint_val), and RUN of the code it deposits -- restricted to host-safe commands (simh_fuzz.c). */
#define FUZZ_MODE FUZZ_SCRIPT_CMDS

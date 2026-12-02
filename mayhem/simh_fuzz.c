/*
 * mayhem/simh_fuzz.c -- in-process libFuzzer harness for the SIMH simulators.
 *
 * Every SIMH simulator is the shared SCP framework (scp.c + sim_*.c) plus one machine's CPU and
 * devices. This harness is linked into a simulator built with -Dmain=simh_main. It runs the
 * simulator's own main() ONCE (with a one-line "exit" script, so all SCP/timer/console/device
 * initialisation happens exactly as for the shipped binary -- that init costs ~1 s, which is why
 * the harness is in-process instead of exec'ing the binary per input), then feeds each input
 * through SCP's own public command interpreter (do_cmd / find_cmd), i.e. the same entry points
 * a user's command file reaches.
 *
 * Mode (compile-time, FUZZ_MODE):
 *   FUZZ_FILE    the input is a FILE that a fixed SCP script consumes as %1 (LOAD, ATTACH, ...).
 *                FUZZ_SCRIPT is that script; FUZZ_FMTS (optional) is a ';'-separated list of
 *                format names: the first input byte picks one (passed as %2), the rest is the file.
 *   FUZZ_SCRIPT_CMDS the input is an SCP command script. Each line's command is resolved with
 *                SCP's own find_cmd() and run only if its handler is on an allow-list of commands
 *                that cannot touch the host (EXAMINE/DEPOSIT, EVALUATE, SHOW, RESET, ECHO, DIR,
 *                RUN/GO/STEP/BOOT under a fixed instruction run limit). Shell escapes, file
 *                creation/removal, logging, sockets, SET (SET LOG/DEFAULT/CONSOLE TELNET ...) are
 *                rejected by handler, not by matching raw text.
 *
 * State kept across inputs on purpose: the initialised simulator. Right after start-up the harness
 * SAVEs it (scp.c sim_save) and copies every device register's bytes; before each input every unit
 * is detached, that snapshot is RESTOREd (sim_rest -D -Q: registers, unit flags, capacities, device
 * enables, memory), the register bytes are copied back (CPU PC/IF/DF/MQ/SR, R0-R7, PSW ...: reset
 * routines leave them alone; this is the only snapshot on simulators built with FUZZ_NO_SAVE,
 * whose SAVE is unusable), then the machine gets a power-up reset ("reset -p all"), main
 * memory zeroed (as "deposit all 0" would) and a fresh run limit, so an input's result depends only
 * on that input. All files live in a private
 * scratch directory under $TMPDIR, which is also the cwd and $HOME (so no simh.ini is picked up).
 */
#include "sim_defs.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>

extern int simh_main (int argc, char *argv[]);
extern t_stat detach_all (int32 start, t_bool shutdown);
extern t_stat run_cmd (int32 flag, CONST char *ptr);
extern t_stat dir_cmd (int32 flg, CONST char *ptr);
extern t_stat echo_cmd (int32 flag, CONST char *ptr);
extern t_stat sim_save (FILE *sfile);
extern t_stat sim_rest (FILE *rfile);

#define FUZZ_FILE 1
#define FUZZ_SCRIPT_CMDS 2

#ifndef FUZZ_INFILE                    /* the input file's name in the scratch dir (some devices */
#define FUZZ_INFILE "fuzzinput"         /* pick the image format by its extension) */
#endif

#ifndef FUZZ_RUNLIMIT
#define FUZZ_RUNLIMIT "20000"
#endif

static char workdir[1024];
static int origdir = -1;                /* the caller's cwd: restored after each input */
static char infile[1100];
static char scriptfile[1100];
static char basefile[1100];             /* SAVE of the freshly initialised machine */

static void write_file (const char *path, const void *data, size_t len)
{
FILE *f = fopen (path, "wb");
if (f == NULL) {
    perror (path);
    abort ();
    }
if (len && fwrite (data, 1, len, f) != len)
    abort ();
fclose (f);
}

static void quiet_cmd (const char *cmd)
{
char gbuf[CBUFSIZE];
CONST char *cptr;
CTAB *cmdp;

cptr = get_glyph (cmd, gbuf, 0);
cmdp = find_cmd (gbuf);
if (cmdp)
    (void) cmdp->action (cmdp->arg, cptr);
}

static void leave_workdir (void)        /* so the fuzzer's own relative paths keep working */
{
if (origdir >= 0 && fchdir (origdir) != 0)
    abort ();
}

/* Zero main memory through the CPU device's own deposit routine -- what "deposit all 0" does,
   without SCP's per-word command overhead (which costs ~170 ms per input under ASan). */
static void clear_memory (void)
{
DEVICE *dptr = sim_devices[0];
UNIT *uptr = dptr ? dptr->units : NULL;
t_addr a, incr;

if (dptr == NULL || uptr == NULL || dptr->deposit == NULL)
    return;
incr = dptr->aincr ? dptr->aincr : 1;
for (a = 0; a < uptr->capac; a += incr)
    (void) dptr->deposit (0, a, uptr, 0);
}

/* Remove anything an earlier input left in the scratch dir (only the harness's own files stay). */
static void wipe_workdir (void)
{
DIR *d = opendir (".");
struct dirent *e;

if (d == NULL)
    abort ();
while ((e = readdir (d)) != NULL) {
    if (!strcmp (e->d_name, ".") || !strcmp (e->d_name, "..") ||
        !strcmp (e->d_name, FUZZ_INFILE) || !strcmp (e->d_name, "fuzz.do") ||
        !strcmp (e->d_name, "baseline.sav"))
        continue;
    if (unlink (e->d_name) != 0)
        (void) rmdir (e->d_name);
    }
closedir (d);
}

/* Register image: the bytes of every device's every register (the REG table's own loc/stride/size;
   element j of a register is size bytes at loc + j*stride), captured once after start-up and
   copied back before each input. An element is clamped to the stride: VBRDATA declares size as the
   whole array's sizeof but steps by stride (wd/8), so size alone would run past the array. Device reset routines leave most registers alone (pdp8 cpu_reset
   keeps PC/IF/MQ/SR, pdp11 cpu_reset keeps R0-R7/SP/PC), so without this one input's registers
   would be the next input's starting state. This covers every simulator, including the PDP-11,
   whose SAVE cannot be used (see FUZZ_NO_SAVE). */
typedef struct {
    REG *rptr;
    size_t elem;                        /* bytes per element */
    void *loc;                          /* rptr->loc at capture: restored only if unchanged */
    uint32 qptr;
    unsigned char *bytes;               /* depth * elem bytes */
    } REGIMG;

static REGIMG *regimg;
static size_t nregimg;

static void capture_registers (void)
{
DEVICE *dptr;
REG *rptr;
size_t n = 0, i;
uint32 j;

for (i = 0; (dptr = sim_devices[i]) != NULL; i++)
    for (rptr = dptr->registers; rptr && rptr->name; rptr++)
        n++;
regimg = calloc (n ? n : 1, sizeof (*regimg));
if (regimg == NULL)
    abort ();
for (i = 0; (dptr = sim_devices[i]) != NULL; i++)
    for (rptr = dptr->registers; rptr && rptr->name; rptr++) {
        uint32 depth = rptr->depth ? rptr->depth : 1;
        REGIMG *r;

        if (rptr->loc == NULL || rptr->size == 0)
            continue;
        r = &regimg[nregimg++];
        r->rptr = rptr;
        r->elem = ((depth > 1) && rptr->stride && (rptr->size > rptr->stride)) ? rptr->stride : rptr->size;
        r->loc = rptr->loc;
        r->qptr = rptr->qptr;
        r->bytes = malloc ((size_t) depth * r->elem + 1);
        if (r->bytes == NULL)
            abort ();
        for (j = 0; j < depth; j++)
            memcpy (r->bytes + (size_t) j * r->elem,
                    (char *) rptr->loc + (size_t) j * rptr->stride, r->elem);
        }
}

static void restore_registers (void)
{
size_t i;
uint32 j;

for (i = 0; i < nregimg; i++) {
    REGIMG *r = &regimg[i];
    REG *rptr = r->rptr;
    uint32 depth = rptr->depth ? rptr->depth : 1;

    if (rptr->loc != r->loc)
        continue;
    if (rptr->qptr != r->qptr)          /* write only what changed: some REG tables and */
        rptr->qptr = r->qptr;           /* register locations are const (read-only memory) */
    for (j = 0; j < depth; j++) {
        char *p = (char *) rptr->loc + (size_t) j * rptr->stride;
        const unsigned char *b = r->bytes + (size_t) j * r->elem;

        if (memcmp (p, b, r->elem) != 0)
            memcpy (p, b, r->elem);
        }
    }
}

static void prepare_machine (void)
{
if (chdir (workdir) != 0)
    abort ();
detach_all (0, FALSE);
wipe_workdir ();
#ifndef FUZZ_NO_SAVE
{                                       /* undo whatever the previous input set (registers, unit flags,
                                           capacity, device enables) with SCP's own RESTORE of the
                                           start-up state; -D: no detach/attach, -Q: no warnings */
FILE *f = fopen (basefile, "rb");

if (f == NULL)
    abort ();
sim_switches = SWMASK ('D') | SWMASK ('Q');
if (sim_rest (f) != SCPE_OK)
    abort ();
fclose (f);
sim_switches = 0;
}
#endif
restore_registers ();
quiet_cmd ("reset -p all");
clear_memory ();
quiet_cmd ("set runlimit " FUZZ_RUNLIMIT " instructions");
}

int LLVMFuzzerInitialize (int *argc, char ***argv)
{
const char *tmp = getenv ("TMPDIR");
static char prog[] = "simh-fuzz";
static char quiet[] = "-q";
char *margv[4];

(void) argc; (void) argv;
if (tmp == NULL || *tmp == 0)
    tmp = "/tmp";
snprintf (workdir, sizeof (workdir), "%s/simhfuzzXXXXXX", tmp);
if (mkdtemp (workdir) == NULL) {
    perror ("mkdtemp");
    abort ();
    }
origdir = open (".", O_RDONLY | O_DIRECTORY);
if (chdir (workdir) != 0)
    abort ();
setenv ("HOME", workdir, 1);
snprintf (infile, sizeof (infile), "%s/" FUZZ_INFILE, workdir);
snprintf (scriptfile, sizeof (scriptfile), "%s/fuzz.do", workdir);
snprintf (basefile, sizeof (basefile), "%s/baseline.sav", workdir);
write_file (scriptfile, "exit\n", 5);
margv[0] = prog;
margv[1] = quiet;
margv[2] = scriptfile;
margv[3] = NULL;
(void) simh_main (3, margv);            /* full simulator initialisation, then returns */
#ifndef FUZZ_NO_SAVE
{                                       /* the start-up state prepare_machine() restores */
FILE *f = fopen (basefile, "wb");

if ((f == NULL) || (sim_save (f) != SCPE_OK))
    abort ();
fclose (f);
}
#endif
capture_registers ();
#if FUZZ_MODE == FUZZ_FILE
write_file (scriptfile, FUZZ_SCRIPT, strlen (FUZZ_SCRIPT));
#endif
leave_workdir ();
return 0;
}

#if FUZZ_MODE == FUZZ_FILE

#ifndef FUZZ_FMTS
#define FUZZ_FMTS ""
#endif

int LLVMFuzzerTestOneInput (const uint8_t *data, size_t size)
{
char cmd[3 * 1100];
char fmt[64] = "";

if (*FUZZ_FMTS) {                       /* first byte selects the container format */
    char fmts[] = FUZZ_FMTS;
    char *names[32];
    int n = 0;
    char *p;

    if (size < 1)
        return -1;
    for (p = strtok (fmts, ";"); p && n < 32; p = strtok (NULL, ";"))
        names[n++] = p;
    strlcpy (fmt, names[data[0] % n], sizeof (fmt));
    data++;
    size--;
    }
write_file (infile, data, size);
prepare_machine ();
snprintf (cmd, sizeof (cmd), "\"%s\" \"%s\" %s", scriptfile, infile, fmt);
(void) do_cmd (0, cmd);
detach_all (0, FALSE);
leave_workdir ();
return 0;
}

#elif FUZZ_MODE == FUZZ_SCRIPT_CMDS

static int allowed (CTAB *cmdp)
{
return (cmdp->action == &exdep_cmd) || (cmdp->action == &eval_cmd) ||
       (cmdp->action == &show_cmd) || (cmdp->action == &reset_cmd) ||
       (cmdp->action == &echo_cmd) || (cmdp->action == &dir_cmd) ||
       (cmdp->action == &run_cmd);
}

/* SHOW and EXAMINE parse their modifiers with get_sim_opt (..., CMD_OPT_OF, ...) (scp.c), which
   takes an '@name' modifier as an OUTPUT FILE and opens it with sim_fopen (name, "a"): any host
   path, appended to, persisting across inputs. A SHOW/EXAMINE/DEPOSIT line (DEPOSIT shares
   exdep_cmd) is therefore run only if it contains no '@' at all -- stricter than get_sim_opt's own
   rule, so no unescaping or token-boundary subtlety can reach the output-file branch. */
static int may_open_ofile (CTAB *cmdp, const char *cptr)
{
return ((cmdp->action == &show_cmd) || (cmdp->action == &exdep_cmd)) &&
       (strchr (cptr, '@') != NULL);
}

int LLVMFuzzerTestOneInput (const uint8_t *data, size_t size)
{
char line[CBUFSIZE];
char gbuf[CBUFSIZE];
size_t pos = 0;
int lines = 0;

prepare_machine ();
while (pos < size && lines < 64) {
    size_t n = 0;
    CONST char *cptr;
    CTAB *cmdp;

    while (pos < size && data[pos] != '\n' && n < sizeof (line) - 1)
        line[n++] = (char) data[pos++];
    while (pos < size && data[pos] != '\n')     /* drop the rest of an over-long line */
        pos++;
    pos++;
    line[n] = 0;
    lines++;
    if (strlen (line) != n)                     /* embedded NUL: not a text command line */
        continue;
    sim_switches = 0;
    cptr = get_glyph_cmd (line, gbuf);
    if (gbuf[0] == 0)
        continue;
    cmdp = find_cmd (gbuf);
    if (cmdp == NULL || !allowed (cmdp) || may_open_ofile (cmdp, cptr))
        continue;
    if (cmdp->action == &run_cmd)              /* every RUN/GO/STEP/BOOT gets a fresh bound */
        quiet_cmd ("set runlimit " FUZZ_RUNLIMIT " instructions");
    (void) cmdp->action (cmdp->arg, cptr);
    }
detach_all (0, FALSE);
leave_workdir ();
return 0;
}

#else
#error "define FUZZ_MODE"
#endif

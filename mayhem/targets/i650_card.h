/* i650_card: the input is a card deck read by the IBM 650 simulator's CARDDECK PRINT command
 * (i650_sys.c), which attaches it to the 533 reader (cdr_attach -> sim_card_attach) and reads every
 * card through sim_card.c sim_read_card: the AUTO format sniffer and the BIN/TEXT/BCD/CBN/EBCDIC/
 * OCTAL decoders. The first input byte picks the reader format (%2). */
#define FUZZ_MODE FUZZ_FILE
#define FUZZ_FMTS "AUTO;BIN;TEXT;BCD;CBN;EBCDIC;OCTAL"
#define FUZZ_SCRIPT \
  "set cdr0 format=%2\n" \
  "carddeck -q print %1\n"

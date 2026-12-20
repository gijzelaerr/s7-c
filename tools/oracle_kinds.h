/* The answers of the s7-lean decoder oracle protocol (DecodeMain.lean), shared by the C and
 * C++ oracles. */
#ifndef S7_ORACLE_KINDS_H
#define S7_ORACLE_KINDS_H

#ifdef __cplusplus
extern "C" {
#endif

/* The answer line (without newline) to one request line; the caller frees it. NULL only when
 * memory runs out. */
char *s7_oracle_answer(const char *line);

#ifdef __cplusplus
}
#endif

#endif

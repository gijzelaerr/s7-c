/* Decoder oracle for the s7-lean conformance corpus: reads one request per line and prints
 * one answer per line, as DecodeMain.lean does (conformance/v1/README.md, "The oracle"). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "oracle_kinds.h"

int main(void) {
    size_t capacity = 1 << 16;
    char *line = malloc(capacity);
    if (line == NULL) return 1;
    for (;;) {
        size_t size = 0;
        int c;
        while ((c = getchar()) != EOF && c != '\n') {
            if (size + 1 >= capacity) {
                capacity *= 2;
                char *grown = realloc(line, capacity);
                if (grown == NULL) return 1;
                line = grown;
            }
            line[size++] = (char)c;
        }
        if (size == 0 && c == EOF) break;
        line[size] = '\0';
        char *answer = s7_oracle_answer(line);
        if (answer == NULL) return 1;
        puts(answer);
        free(answer);
        fflush(stdout);
        if (c == EOF) break;
    }
    free(line);
    return 0;
}

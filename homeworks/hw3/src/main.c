#include "hw3.h"

#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
  bool verbose = argc > 1 && strcmp(argv[1], "--verbose") == 0;
  int file_arg = verbose ? 2 : 1;

  if (argc != file_arg + 1 || argv[file_arg][0] == '-') {
    fprintf(stderr, "Usage: %s [--verbose] FILE\n", argv[0]);

    return 2;
  }

#ifdef SIGPIPE
  signal(SIGPIPE, SIG_IGN);
#endif

  const char *path = argv[file_arg];
  FILE *file = fopen(path, "rb");

  if (!file) {
    fprintf(stderr, "%s: error: cannot read input\n", path);

    return 1;
  }

  unsigned char *input = NULL;
  size_t length = 0;
  int loaded = lexer_read_input(file, HW1_MAX_INPUT_SIZE, &input, &length);
  int closed = fclose(file);

  if (loaded <= 0 || closed != 0) {
    if (loaded == 0) {
      fprintf(stderr, "%s: error: input exceeds %zu bytes\n", path,
              HW1_MAX_INPUT_SIZE);
    } else {
      fprintf(stderr, "%s: error: cannot read input\n", path);
    }
    free(input);

    return 1;
  }

  char error[256];
  Automaton *automaton = automaton_build(error, sizeof error);

  if (!automaton) {
    fprintf(stderr, "hw3: error: %s\n", error);
    free(input);

    return 1;
  }

  Arena arena = {0};
  Node *module = parse_source(automaton, path, input, length, &arena);
  int status = 1;

  free(input);
  automaton_free(automaton);
  if (module) {
    desugar_module(module, &arena);
    Hw3Result result = hw3_analyze(module, &arena);

    status = result.diagnostics != NULL;
    for (const Hw3Diagnostic *item = result.diagnostics; item;
         item = item->next) {
      fprintf(stderr, "%s:%zu:%zu: error: %s\n", path, item->line, item->column,
              item->message);
    }
    if (verbose) {
      hw3_print(stdout, &result);
    } else {
      hw3_print_compact(stdout, &result);
    }
    if (fflush(stdout) == EOF || ferror(stdout)) {
      fputs("hw3: error: cannot write standard output\n", stderr);
      status = 1;
    }
  }
  arena_free(&arena);

  return status;
}

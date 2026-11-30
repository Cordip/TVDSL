#ifndef HW3_H
#define HW3_H

#include "hw2.h"

typedef enum {
  HW3_UNKNOWN,
  HW3_INT,
  HW3_INT_ARRAY,
  HW3_BOOL,
  HW3_TUPLE
} Hw3TypeKind;

typedef struct {
  Hw3TypeKind kind;
  const Hw3TypeKind *items; /* HW3_TUPLE only, in returns order. */
  size_t count;
} Hw3Type;

typedef struct Hw3Diagnostic {
  size_t line, column;
  const char *message;
  const struct Hw3Diagnostic *next;
} Hw3Diagnostic;

typedef struct {
  const Node *module;
  const struct Hw3Annotations *annotations;
  const Hw3Diagnostic *diagnostics;
} Hw3Result;

/* Analyze a successfully parsed, desugared module in its own arena. The
   module stays immutable and the result's pointers live until arena_free. */
Hw3Result hw3_analyze(const Node *module, Arena *arena);

/* Expressed or inferred type of an expression or declaration. HW3_UNKNOWN
   also represents nodes without a type annotation, such as statements. */
Hw3Type hw3_type_of(const Hw3Result *result, const Node *node);

/* Print the detailed typed tree, including positions and node IDs. */
void hw3_print(FILE *output, const Hw3Result *result);

/* Print signatures and statement trees with inline types. */
void hw3_print_compact(FILE *output, const Hw3Result *result);

#endif

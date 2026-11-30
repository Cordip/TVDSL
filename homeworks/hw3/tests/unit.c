#include "hw3.h"

/* Keep regression checks enabled with release build flags. */
#undef NDEBUG
#include <assert.h>
#include <string.h>

static Hw3Result analyze(const Automaton *lexer, Arena *arena,
                         const char *source) {
  Node *module = parse_source(lexer, "<unit>", (const unsigned char *)source,
                              strlen(source), arena);

  assert(module);
  desugar_module(module, arena);
  return hw3_analyze(module, arena);
}

static void expect_locals(const Hw3Result *result, const Node *function,
                          const Hw3TypeKind *types, size_t count) {
  const Node *local = function->as.function.locals;

  for (size_t i = 0; i < count; ++i) {
    assert(local && hw3_type_of(result, local).kind == types[i]);
    local = local->next;
  }
  assert(!local);
}

static const Hw3Diagnostic *expect_error(const Hw3Diagnostic *error,
                                         size_t line, const char *message) {
  if (!error || error->line != line || !strstr(error->message, message)) {
    fprintf(stderr, "Expected line %zu: %s; got line %zu: %s\n", line, message,
            error ? error->line : 0, error ? error->message : "<none>");
  }
  assert(error && error->line == line && error->column > 0);
  assert(strstr(error->message, message));
  return error->next;
}

static void valid_module(const Automaton *lexer) {
  static const char source[] =
      "function main(a:int[], n:int) requires choose(n) returns r:int\n"
      "  ensures choose(r) uses choose, copy, length, after:int {\n"
      "  choose, copy = pair(a, n);\n"
      "  length = length(copy);\n"
      "  while (choose > 0) invariant choose(copy[0]) { choose = choose - 1; "
      "}\n"
      "  assert forall (k:int | choose(k)) and exists (k:int | choose(k));\n"
      "  assume choose(n);\n"
      "  r = choose(length) + even(n) + after;\n"
      "}\n"
      "function pair(a:int[], n:int) returns x:int, y:int[] { x = n; y = a; }\n"
      "choose(n:int) => known(n);\n"
      "known(n:int) => choose(n);\n"
      "function choose(n:int) returns r:int { r = n; }\n"
      "function even(n:int) returns r:int { r = odd(n); }\n"
      "function odd(n:int) returns r:int { r = even(n); }\n";
  Arena arena = {0};
  Hw3Result result = analyze(lexer, &arena, source);
  const Node *function = result.module->as.module.items;
  const Node *first = function->as.function.body->as.block.statements;
  const Node *tuple = first->as.tuple_assign.call;
  Hw3Type type = hw3_type_of(&result, tuple);

  assert(!result.diagnostics);
  assert(type.kind == HW3_TUPLE && type.count == 2);
  assert(type.items[0] == HW3_INT && type.items[1] == HW3_INT_ARRAY);
  assert(hw3_type_of(&result, first->as.tuple_assign.targets).kind == HW3_INT);
  assert(hw3_type_of(&result, function->as.function.precondition).kind ==
         HW3_BOOL);
  assert(!function->next->as.function.precondition);
  assert(!function->next->as.function.postcondition);
  assert(function->as.function.locals->as.var_def.type == TYPE_NONE);
  expect_locals(&result, function,
                (Hw3TypeKind[]){HW3_INT, HW3_INT_ARRAY, HW3_INT, HW3_INT}, 4);

  Hw3Result second = hw3_analyze(result.module, &arena);

  assert(!second.diagnostics);
  assert(hw3_type_of(&second, tuple).items[1] == HW3_INT_ARRAY);
  assert(hw3_type_of(&result, tuple).items[0] == HW3_INT);
  arena_free(&arena);
}

static void statement_order(const Automaton *lexer) {
  static const char source[] =
      "function paths(src:int[]) returns r:int uses x, a, b, y, z, spare {\n"
      "  x = length(1);\n"
      "  x = src;\n"
      "  a[0] = 42;\n"
      "  b[0] = b[0];\n"
      "  b = 7;\n"
      "  if (true) { y = 1; } else { y = src; }\n"
      "  while (false) { z = 1; }\n"
      "  r = a[0] + y + z + b;\n"
      "}\n";
  Arena arena = {0};
  Hw3Result result = analyze(lexer, &arena, source);
  const Hw3Diagnostic *error = result.diagnostics;

  error = expect_error(error, 2, "argument 1 of function 'length'");
  error =
      expect_error(error, 5, "type of local 'b' is unknown before assignment");
  error = expect_error(error, 7, "assignment: expected int, found int[]");
  error = expect_error(error, 1, "cannot infer type of local 'spare'");
  assert(!error);
  expect_locals(&result, result.module->as.module.items,
                (Hw3TypeKind[]){HW3_INT_ARRAY, HW3_INT_ARRAY, HW3_INT, HW3_INT,
                                HW3_INT, HW3_UNKNOWN},
                6);
  arena_free(&arena);
}

static void tuple_errors(const Automaton *lexer) {
  static const char source[] =
      "function pair(a:int[]) returns x:int, y:int[] { x = 1; y = a; }\n"
      "function single() returns r:int { r = 1; }\n"
      "function tuples(a:int[]) returns r:int uses x, y:int, z, w {\n"
      "  x, y = pair(a);\n"
      "  x = a;\n"
      "  z, z = pair(x);\n"
      "  z, w = single();\n"
      "  z, a = pair(a);\n"
      "  z, y, w = pair(1);\n"
      "  y, y = pair(a);\n"
      "  z, w = pair(a);\n"
      "  r = z;\n"
      "}\n";
  Arena arena = {0};
  Hw3Result result = analyze(lexer, &arena, source);
  const Node *function = result.module->as.module.items->next->next;
  const Node *invalid = function->as.function.body->as.block.statements;
  const Node *duplicate = invalid->next->next->as.tuple_assign.targets;
  const Node *bad_call = invalid->next->next->next->next->next;
  const Hw3Diagnostic *error = result.diagnostics;

  assert(error && error->column == 6);
  error = expect_error(error, 4, "tuple target: expected int, found int[]");
  error = expect_error(error, 6, "duplicate tuple target 'z'");
  error =
      expect_error(error, 7, "tuple assignment: expected 2 results, found 1");
  error = expect_error(error, 8, "cannot assign to parameter 'a'");
  error = expect_error(error, 9, "argument 1 of function 'pair'");
  error =
      expect_error(error, 9, "tuple assignment: expected 3 results, found 2");
  error = expect_error(error, 9, "tuple target: expected int, found int[]");
  error = expect_error(error, 10, "duplicate tuple target 'y'");
  error = expect_error(error, 10, "tuple target: expected int, found int[]");
  assert(!error);
  assert(hw3_type_of(&result, invalid->as.tuple_assign.targets).kind ==
         HW3_UNKNOWN);
  assert(hw3_type_of(&result, invalid->as.tuple_assign.call).kind == HW3_TUPLE);
  assert(hw3_type_of(&result, duplicate).kind == HW3_UNKNOWN);
  assert(hw3_type_of(&result, duplicate->next).kind == HW3_UNKNOWN);
  assert(hw3_type_of(&result, bad_call->as.tuple_assign.call).kind ==
         HW3_UNKNOWN);
  assert(hw3_type_of(&result, bad_call->as.tuple_assign.targets).kind ==
         HW3_UNKNOWN);
  expect_locals(&result, function,
                (Hw3TypeKind[]){HW3_INT_ARRAY, HW3_INT, HW3_INT, HW3_INT_ARRAY},
                4);
  arena_free(&arena);
}

static void scopes(const Automaton *lexer) {
  static const char source[] =
      "flag(n:int) => forall (n:int | n > 0);\n"
      "flag(a:int[]) => true;\n"
      "function dup(n:int) returns r:int { r = n; }\n"
      "function dup(a:int[]) returns r:int { r = 1; }\n"
      "function length(x:int) returns r:int { r = x; }\n"
      "function run(n:int) requires output > 0 returns output:int\n"
      "  ensures v > 0 uses v:int, v:int[] {\n"
      "  assert forall (q:int | exists (q:int | flag(q)));\n"
      "  assert q > 0;\n"
      "  v = 214748364812345678901234567890;\n"
      "  output = dup(v);\n"
      "}\n";
  Arena arena = {0};
  Hw3Result result = analyze(lexer, &arena, source);
  const Hw3Diagnostic *error = result.diagnostics;

  error = expect_error(error, 2, "duplicate declaration of formula 'flag'");
  error = expect_error(error, 4, "duplicate declaration of function 'dup'");
  error = expect_error(error, 5, "duplicate declaration of function 'length'");
  error = expect_error(error, 1, "duplicate quantifier variable 'n'");
  error = expect_error(error, 6, "unknown variable 'output'");
  error = expect_error(error, 7, "unknown variable 'v'");
  error = expect_error(error, 7, "duplicate declaration of variable 'v'");
  error = expect_error(error, 8, "duplicate quantifier variable 'q'");
  error = expect_error(error, 9, "unknown variable 'q'");
  assert(!error);
  arena_free(&arena);
}

static void array_errors(const Automaton *lexer) {
  static const char source[] =
      "function errors(index:int[], val:int[]) returns r:int uses a {\n"
      "  a[index][0] = 2;\n"
      "  a[0][0] = 2;\n"
      "  a[0] = val;\n"
      "  a[0] = 1;\n"
      "  r = a[0][0];\n"
      "}\n";
  Arena arena = {0};
  Hw3Result result = analyze(lexer, &arena, source);
  const Node *function = result.module->as.module.items;
  const Node *nested = function->as.function.body->as.block.statements->next;
  const Node *update = nested->as.assign.value;
  const Node *prefix = update->as.update.value->as.update.array;
  const Hw3Diagnostic *error = result.diagnostics;

  error = expect_error(error, 2, "array index: expected int, found int[]");
  error = expect_error(error, 3, "updated value: expected int[], found int");
  error = expect_error(error, 4, "array element: expected int, found int[]");
  error = expect_error(error, 6, "indexed value: expected int[], found int");
  assert(!error);
  assert(hw3_type_of(&result, prefix).kind == HW3_UNKNOWN);
  assert(hw3_type_of(&result, prefix->as.index.array).kind == HW3_UNKNOWN);
  assert(hw3_type_of(&result, prefix->as.index.index).kind == HW3_INT);
  expect_locals(&result, function, (Hw3TypeKind[]){HW3_INT_ARRAY}, 1);
  arena_free(&arena);
}

int main(void) {
  char error[256];
  Automaton *lexer = automaton_build(error, sizeof error);

  assert(lexer);
  valid_module(lexer);
  statement_order(lexer);
  tuple_errors(lexer);
  scopes(lexer);
  array_errors(lexer);
  automaton_free(lexer);
  puts("5 C API test groups passed");

  return 0;
}

#include "hw3.h"

#include "types.h"
#include "util/common.h"

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  const Node *node;
  Hw3Type type;
  unsigned mismatches;
} Annotation;

struct Hw3Annotations {
  Annotation *slots;
  size_t size, count;
};

typedef struct Binding {
  const char *name;
  struct Binding *next;
  const Node *declaration, *parameters;
  Hw3Type type;
  size_t parameter_count;
  bool readonly, inference_error;
} Binding;

typedef struct {
  Binding **buckets;
  size_t size;
} Names;

typedef struct {
  Arena *arena, *local_arena;
  Hw3Result result;
  struct Hw3Annotations annotations;
  Hw3Diagnostic *last_error;
  size_t errors;
  Names functions, formulas, variables;
  Binding *quantifiers;
} Checker;

typedef enum { CALL_VALUE, CALL_FORMULA, CALL_TUPLE } CallContext;

typedef struct {
  Hw3Type result;
  bool valid;
} CheckedCall;

static Hw3Type scalar(Hw3TypeKind kind) { return (Hw3Type){.kind = kind}; }

static Hw3TypeKind declared_type(const Node *node) {
  switch (node->as.var_def.type) {
  case TYPE_INT:
    return HW3_INT;
  case TYPE_INT_ARRAY:
    return HW3_INT_ARRAY;
  case TYPE_NONE:
    return HW3_UNKNOWN;
  }
  return HW3_UNKNOWN;
}

static size_t list_size(const Node *node) {
  size_t count = 0;

  for (; node; node = node->next) {
    ++count;
  }
  return count;
}

static Annotation *annotation_slot(const struct Hw3Annotations *table,
                                   const Node *node) {
  uintptr_t address = (uintptr_t)node;
  size_t slot = ((address >> 4) * (uintptr_t)2654435761u) & (table->size - 1);

  while (table->slots[slot].node && table->slots[slot].node != node) {
    slot = (slot + 1) & (table->size - 1);
  }
  return &table->slots[slot];
}

static Annotation *annotation_find(const struct Hw3Annotations *table,
                                   const Node *node) {
  if (!table->size) {
    return NULL;
  }
  Annotation *entry = annotation_slot(table, node);

  return entry->node ? entry : NULL;
}

static void annotate(Checker *c, const Node *node, Hw3Type type) {
  struct Hw3Annotations *table = &c->annotations;
  Annotation *entry = annotation_find(table, node);

  if (entry) {
    entry->type = type;
    return;
  }
  if (table->count == table->size / 2) {
    Annotation *old_slots = table->slots;
    size_t old_size = table->size;

    table->size = old_size ? old_size * 2 : 128;
    table->slots = xcalloc(table->size, sizeof *table->slots);
    for (size_t i = 0; i < old_size; ++i) {
      if (old_slots[i].node) {
        *annotation_slot(table, old_slots[i].node) = old_slots[i];
      }
    }
    free(old_slots);
  }
  *annotation_slot(table, node) = (Annotation){.node = node, .type = type};
  ++table->count;
}

Hw3Type hw3_type_of(const Hw3Result *result, const Node *node) {
  Annotation *entry = annotation_find(result->annotations, node);

  return entry ? entry->type : scalar(HW3_UNKNOWN);
}

static void diagnose(Checker *c, const Node *at, const char *format, ...) {
  va_list args, copy;

  va_start(args, format);
  va_copy(copy, args);
  int length = vsnprintf(NULL, 0, format, copy);
  va_end(copy);

  const char *message = "semantic error";

  if (length >= 0) {
    size_t size = (size_t)length + 1;
    char *buffer = arena_alloc(c->arena, size);

    vsnprintf(buffer, size, format, args);
    message = buffer;
  }
  va_end(args);

  Hw3Diagnostic *error = arena_alloc(c->arena, sizeof *error);

  *error = (Hw3Diagnostic){
      .line = at->line, .column = at->column, .message = message};
  if (c->last_error) {
    c->last_error->next = error;
  } else {
    c->result.diagnostics = error;
  }
  c->last_error = error;
  ++c->errors;
}

static Names names_create(Arena *arena, size_t capacity) {
  size_t size = capacity * 2 + 1;

  return (Names){.buckets = arena_alloc(arena, size * sizeof(Binding *)),
                 .size = size};
}

static uint32_t name_hash(const char *name) {
  uint32_t hash = 2166136261u;

  for (const unsigned char *ch = (const unsigned char *)name; *ch; ++ch) {
    hash = (hash ^ *ch) * 16777619u;
  }
  return hash;
}

static Binding **name_slot(Names table, const char *name) {
  Binding **slot = &table.buckets[name_hash(name) % table.size];

  while (*slot && strcmp((*slot)->name, name) != 0) {
    slot = &(*slot)->next;
  }
  return slot;
}

static Binding *declare_name(Arena *arena, Names table, const char *name) {
  Binding **slot = name_slot(table, name);

  if (*slot) {
    return NULL;
  }
  *slot = arena_alloc(arena, sizeof **slot);
  (*slot)->name = name;

  return *slot;
}

static Binding *find_variable(const Checker *c, const char *name) {
  for (Binding *var = c->quantifiers; var; var = var->next) {
    if (strcmp(var->name, name) == 0) {
      return var;
    }
  }
  return *name_slot(c->variables, name);
}

static bool expect_type(Checker *c, const Node *at, const char *role,
                        Hw3TypeKind expected, Hw3TypeKind actual) {
  if (actual != HW3_UNKNOWN && actual != expected) {
    diagnose(c, at, "%s: expected %s, found %s", role, type_name(expected),
             type_name(actual));
  }
  return actual == expected;
}

static Hw3Type expression(Checker *c, const Node *node, bool predicate);

static bool expect_expression(Checker *c, const Node *node, const char *role,
                              Hw3TypeKind expected) {
  Hw3Type actual = expression(c, node, expected == HW3_BOOL);

  if (actual.kind != HW3_UNKNOWN && actual.kind != expected) {
    /* A desugared index can be checked through two different parents. */
    Annotation *entry = annotation_find(&c->annotations, node);
    unsigned mismatch = 1u << expected;

    if (entry->mismatches & mismatch) {
      return false;
    }
    entry->mismatches |= mismatch;
  }
  return expect_type(c, node, role, expected, actual.kind);
}

static CheckedCall check_call(Checker *c, const Node *node,
                              CallContext context) {
  bool formula = context == CALL_FORMULA;
  const char *category = formula ? "formula" : "function";
  const char *name = node->as.call.name;
  const Binding *callee =
      *name_slot(formula ? c->formulas : c->functions, name);
  size_t errors = c->errors;

  if (!callee) {
    diagnose(c, node, "unknown %s '%s'", category, name);
  } else if (context == CALL_VALUE && callee->type.kind == HW3_TUPLE) {
    diagnose(c, node,
             "function '%s' returns multiple values; use tuple assignment",
             name);
  }

  const Node *parameter = callee ? callee->parameters : NULL;
  size_t count = 0;
  bool arguments_valid = true;

  for (const Node *arg = node->as.call.args; arg; arg = arg->next) {
    ++count;
    Hw3Type argument = expression(c, arg, false);

    if (argument.kind == HW3_UNKNOWN) {
      arguments_valid = false;
    }

    if (parameter) {
      Hw3TypeKind expected = declared_type(parameter);

      if (argument.kind != HW3_UNKNOWN && argument.kind != expected) {
        diagnose(c, arg, "argument %zu of %s '%s': expected %s, found %s",
                 count, category, name, type_name(expected),
                 type_name(argument.kind));
      }
      parameter = parameter->next;
    }
  }
  if (!callee) {
    return (CheckedCall){0};
  }

  size_t expected_count = callee->parameter_count;

  if (expected_count != count) {
    diagnose(c, node, "%s '%s': expected %zu arguments, found %zu", category,
             name, expected_count, count);
  }
  return (CheckedCall){.result = callee->type,
                       .valid = arguments_valid && errors == c->errors};
}

static Hw3TypeKind variable_type(Checker *c, const Node *node) {
  Binding *var = find_variable(c, node->as.var);

  if (!var) {
    diagnose(c, node, "unknown variable '%s'", node->as.var);
    return HW3_UNKNOWN;
  }
  if (var->type.kind == HW3_UNKNOWN) {
    diagnose(c, node, "type of local '%s' is unknown before assignment",
             var->name);
    var->inference_error = true;
  }
  return var->type.kind;
}

static Hw3TypeKind quantifier_type(Checker *c, const Node *node) {
  const Node *declaration = node->as.quantifier.var;
  Binding binder = {.name = declaration->as.var_def.name,
                    .next = c->quantifiers,
                    .type = scalar(declared_type(declaration))};
  bool duplicate = find_variable(c, binder.name) != NULL;

  if (duplicate) {
    diagnose(c, declaration, "duplicate quantifier variable '%s'", binder.name);
  } else {
    c->quantifiers = &binder;
  }
  annotate(c, declaration, binder.type);
  bool valid = expect_expression(c, node->as.quantifier.body, "quantifier body",
                                 HW3_BOOL);

  c->quantifiers = binder.next;
  return !duplicate && valid ? HW3_BOOL : HW3_UNKNOWN;
}

static Hw3Type expression(Checker *c, const Node *node, bool predicate) {
  const Annotation *cached = annotation_find(&c->annotations, node);

  if (cached) {
    return cached->type;
  }

  Hw3Type type = scalar(HW3_UNKNOWN);

  switch (node->kind) {
  case NODE_INT:
    type.kind = HW3_INT;
    break;
  case NODE_BOOL:
    type.kind = HW3_BOOL;
    break;
  case NODE_VAR:
    type.kind = variable_type(c, node);
    break;
  case NODE_CALL: {
    CheckedCall checked =
        check_call(c, node, predicate ? CALL_FORMULA : CALL_VALUE);

    if (checked.valid) {
      type = checked.result;
    }
    break;
  }
  case NODE_UNARY:
  case NODE_NOT: {
    Hw3TypeKind expected = node->kind == NODE_NOT ? HW3_BOOL : HW3_INT;

    if (expect_expression(c, node->as.unary.operand, "unary operand",
                          expected)) {
      type.kind = expected;
    }
    break;
  }
  case NODE_BINARY:
  case NODE_COMPARE:
  case NODE_LOGICAL: {
    Hw3TypeKind expected = node->kind == NODE_LOGICAL ? HW3_BOOL : HW3_INT;
    bool left =
        expect_expression(c, node->as.binary.left, "left operand", expected);
    bool right =
        expect_expression(c, node->as.binary.right, "right operand", expected);

    if (left && right) {
      type.kind = node->kind == NODE_BINARY ? HW3_INT : HW3_BOOL;
    }
    break;
  }
  case NODE_INDEX: {
    bool array = expect_expression(c, node->as.index.array, "indexed value",
                                   HW3_INT_ARRAY);
    bool index =
        expect_expression(c, node->as.index.index, "array index", HW3_INT);

    if (array && index) {
      type.kind = HW3_INT;
    }
    break;
  }
  case NODE_ARRAY_UPDATE: {
    bool array = expect_expression(c, node->as.update.array, "updated value",
                                   HW3_INT_ARRAY);
    bool index =
        expect_expression(c, node->as.update.index, "array index", HW3_INT);
    bool value =
        expect_expression(c, node->as.update.value, "array element", HW3_INT);

    if (array && index && value) {
      type.kind = HW3_INT_ARRAY;
    }
    break;
  }
  case NODE_QUANTIFIER:
    type.kind = quantifier_type(c, node);
    break;
  default:
    assert(!"expected an expression");
  }

  annotate(c, node, type);
  return type;
}

static Binding *assignment_target(Checker *c, const Node *at,
                                  const char *name) {
  Binding *target = find_variable(c, name);

  if (!target) {
    diagnose(c, at, "unknown variable '%s'", name);
  } else if (target->readonly) {
    diagnose(c, at, "cannot assign to parameter '%s'", name);
  }
  return target;
}

static void check_assignment(Checker *c, const Node *node) {
  const char *name = node->as.assign.name;
  const Node *value = node->as.assign.value;
  size_t errors = c->errors;
  Binding *target = assignment_target(c, node, name);
  Hw3TypeKind expected = target ? target->type.kind : HW3_UNKNOWN;
  bool infer = target && expected == HW3_UNKNOWN;
  const Node *base = NULL;

  if (value->kind == NODE_ARRAY_UPDATE) {
    /* Only the synthesized reference gets a provisional array type. */
    base = value->as.update.array;
    annotate(c, base, scalar(infer ? HW3_INT_ARRAY : expected));
  }
  Hw3Type actual = expression(c, value, false);

  if (expected != HW3_UNKNOWN) {
    expect_type(c, value, "assignment", expected, actual.kind);
  }
  if (infer) {
    if (actual.kind != HW3_UNKNOWN && errors == c->errors) {
      target->type = actual;
    } else {
      target->inference_error = true;
      if (base) {
        /* Nested updates share synthetic index prefixes that depend on the
         * base. */
        for (const Node *update = value; update->kind == NODE_ARRAY_UPDATE;
             update = update->as.update.value) {
          annotate(c, update->as.update.array, scalar(HW3_UNKNOWN));
        }
      }
    }
  }
}

static Hw3TypeKind result_at(Hw3Type type, size_t index) {
  if (type.kind == HW3_TUPLE) {
    return index < type.count ? type.items[index] : HW3_UNKNOWN;
  }
  return index == 0 ? type.kind : HW3_UNKNOWN;
}

static bool record_target(const char **names, size_t size, const char *name) {
  size_t slot = name_hash(name) % size;

  while (names[slot]) {
    if (strcmp(names[slot], name) == 0) {
      return false;
    }
    slot = (slot + 1) % size;
  }
  names[slot] = name;
  return true;
}

static void check_tuple(Checker *c, const Node *node) {
  const Node *targets = node->as.tuple_assign.targets;
  const Node *value = node->as.tuple_assign.call;
  size_t errors = c->errors;
  CheckedCall checked = check_call(c, value, CALL_TUPLE);
  Hw3Type type = checked.result;
  size_t count = list_size(targets);
  size_t results = type.kind == HW3_TUPLE ? type.count : 1;
  size_t slots = count * 2 + 1;
  const char **seen = xcalloc(slots, sizeof *seen);
  size_t index = 0;

  /* A known signature can diagnose incompatible targets even with bad
   * arguments. */
  annotate(c, value, checked.valid ? type : scalar(HW3_UNKNOWN));
  if (type.kind != HW3_UNKNOWN && count != results) {
    diagnose(c, value, "tuple assignment: expected %zu results, found %zu",
             count, results);
  }

  for (const Node *at = targets; at; at = at->next, ++index) {
    const char *name = at->as.var;
    const Binding *target;

    if (!record_target(seen, slots, name)) {
      diagnose(c, at, "duplicate tuple target '%s'", name);
      target = find_variable(c, name);
    } else {
      target = assignment_target(c, at, name);
    }
    Hw3TypeKind expected = target ? target->type.kind : HW3_UNKNOWN;

    if (expected != HW3_UNKNOWN) {
      expect_type(c, at, "tuple target", expected, result_at(type, index));
    }
  }
  free(seen);

  index = 0;
  for (const Node *at = targets; at; at = at->next, ++index) {
    Binding *target = find_variable(c, at->as.var);

    if (target && target->type.kind == HW3_UNKNOWN) {
      if (checked.valid && errors == c->errors) {
        target->type = scalar(result_at(type, index));
      } else {
        target->inference_error = true;
      }
    }
    annotate(c, at, target ? target->type : scalar(HW3_UNKNOWN));
  }
}

static void check_statement(Checker *c, const Node *node) {
  if (!node) {
    return;
  }
  switch (node->kind) {
  case NODE_ASSIGN:
    check_assignment(c, node);
    break;
  case NODE_TUPLE_ASSIGN:
    check_tuple(c, node);
    break;
  case NODE_IF:
    expect_expression(c, node->as.if_stmt.condition, "if condition", HW3_BOOL);
    check_statement(c, node->as.if_stmt.then_branch);
    check_statement(c, node->as.if_stmt.else_branch);
    break;
  case NODE_WHILE:
    expect_expression(c, node->as.while_stmt.condition, "while condition",
                      HW3_BOOL);
    if (node->as.while_stmt.invariant) {
      expect_expression(c, node->as.while_stmt.invariant, "invariant",
                        HW3_BOOL);
    }
    check_statement(c, node->as.while_stmt.body);
    break;
  case NODE_BLOCK:
    for (const Node *item = node->as.block.statements; item;
         item = item->next) {
      check_statement(c, item);
    }
    break;
  case NODE_ASSERT:
  case NODE_ASSUME:
    expect_expression(c, node->as.check.predicate,
                      node->kind == NODE_ASSERT ? "assert" : "assume",
                      HW3_BOOL);
    break;
  default:
    assert(!"expected a desugared statement");
  }
}

static void declare_variables(Checker *c, const Node *node, bool readonly) {
  for (; node; node = node->next) {
    const char *name = node->as.var_def.name;
    Binding *var = declare_name(c->local_arena, c->variables, name);
    Hw3Type type = scalar(declared_type(node));

    annotate(c, node, type);
    if (!var) {
      diagnose(c, node, "duplicate declaration of variable '%s'", name);
      continue;
    }
    var->declaration = node;
    var->readonly = readonly;
    var->type = type;
  }
}

static void check_item(Checker *c, const Node *item) {
  Arena locals = {0};

  c->local_arena = &locals;
  if (item->kind == NODE_FORMULA) {
    const Node *params = item->as.formula.params;

    c->variables = names_create(&locals, list_size(params));
    declare_variables(c, params, true);
    expect_expression(c, item->as.formula.body, "formula body", HW3_BOOL);
  } else {
    const Node *params = item->as.function.params;
    const Node *returns = item->as.function.returns;
    const Node *variables = item->as.function.locals;

    c->variables = names_create(
        &locals, list_size(params) + list_size(returns) + list_size(variables));
    declare_variables(c, params, true);
    if (item->as.function.precondition) {
      expect_expression(c, item->as.function.precondition, "requires",
                        HW3_BOOL);
    }
    declare_variables(c, returns, false);
    if (item->as.function.postcondition) {
      expect_expression(c, item->as.function.postcondition, "ensures",
                        HW3_BOOL);
    }
    declare_variables(c, variables, false);
    check_statement(c, item->as.function.body);

    for (const Node *node = variables; node; node = node->next) {
      const Binding *var = find_variable(c, node->as.var_def.name);

      if (var->declaration != node) {
        continue;
      }
      annotate(c, node, var->type);
      if (var->type.kind == HW3_UNKNOWN && !var->inference_error) {
        diagnose(c, node, "cannot infer type of local '%s'", var->name);
      }
    }
  }
  arena_free(&locals);
  c->local_arena = NULL;
}

static Hw3Type function_results(Arena *arena, const Node *returns) {
  if (!returns->next) {
    return scalar(declared_type(returns));
  }
  size_t count = list_size(returns);
  Hw3TypeKind *items = arena_alloc(arena, count * sizeof *items);

  for (size_t i = 0; i < count; ++i, returns = returns->next) {
    items[i] = declared_type(returns);
  }
  return (Hw3Type){.kind = HW3_TUPLE, .items = items, .count = count};
}

static void declare_signatures(Checker *c, Arena *scratch, const Node *items) {
  static const Node length_parameter = {.as.var_def.type = TYPE_INT_ARRAY};
  size_t functions = 1, formulas = 0;

  for (const Node *item = items; item; item = item->next) {
    if (item->kind == NODE_FORMULA) {
      ++formulas;
    } else {
      ++functions;
    }
  }
  c->functions = names_create(scratch, functions);
  c->formulas = names_create(scratch, formulas);
  Binding *builtin = declare_name(scratch, c->functions, "length");

  builtin->parameters = &length_parameter;
  builtin->parameter_count = 1;
  builtin->type = scalar(HW3_INT);

  for (const Node *item = items; item; item = item->next) {
    bool formula = item->kind == NODE_FORMULA;
    const char *name = formula ? item->as.formula.name : item->as.function.name;
    Binding *symbol =
        declare_name(scratch, formula ? c->formulas : c->functions, name);

    if (!symbol) {
      diagnose(c, item, "duplicate declaration of %s '%s'",
               formula ? "formula" : "function", name);
      continue;
    }
    symbol->parameters =
        formula ? item->as.formula.params : item->as.function.params;
    symbol->parameter_count = list_size(symbol->parameters);
    symbol->type = formula
                       ? scalar(HW3_BOOL)
                       : function_results(c->arena, item->as.function.returns);
  }
}

Hw3Result hw3_analyze(const Node *module, Arena *arena) {
  Arena scratch = {0};
  Checker c = {.arena = arena, .result.module = module};
  const Node *items = module->as.module.items;

  declare_signatures(&c, &scratch, items);
  for (const Node *item = items; item; item = item->next) {
    check_item(&c, item);
  }
  arena_free(&scratch);

  struct Hw3Annotations *annotations = arena_alloc(arena, sizeof *annotations);

  *annotations = c.annotations;
  if (annotations->size) {
    size_t bytes = annotations->size * sizeof *annotations->slots;

    annotations->slots = arena_alloc(arena, bytes);
    memcpy(annotations->slots, c.annotations.slots, bytes);
    free(c.annotations.slots);
  }
  c.result.annotations = annotations;

  return c.result;
}

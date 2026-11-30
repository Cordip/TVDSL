#include "hw3.h"

#include "types.h"

#include <assert.h>
#include <stdbool.h>

static void write_type(FILE *output, Hw3Type type) {
  if (type.kind == HW3_TUPLE) {
    fputc('(', output);
    for (size_t i = 0; i < type.count; ++i) {
      if (i) {
        fputs(", ", output);
      }
      fputs(type_name(type.items[i]), output);
    }
    fputc(')', output);
  } else {
    fputs(type_name(type.kind), output);
  }
}

static void print_annotation(FILE *output, const Node *node,
                             const void *context) {
  switch (node->kind) {
  case NODE_PARAM:
  case NODE_LOCAL:
  case NODE_INT:
  case NODE_BOOL:
  case NODE_VAR:
  case NODE_INDEX:
  case NODE_CALL:
  case NODE_UNARY:
  case NODE_BINARY:
  case NODE_COMPARE:
  case NODE_NOT:
  case NODE_LOGICAL:
  case NODE_QUANTIFIER:
  case NODE_ARRAY_UPDATE:
    break;
  default:
    return;
  }

  fputs(" inferred=\"", output);
  write_type(output, hw3_type_of(context, node));
  fputc('"', output);
}

void hw3_print(FILE *output, const Hw3Result *result) {
  ast_print_tree_annotated(output, result->module, print_annotation, result);
}

enum { MAX_INDENT = 12 };

typedef struct {
  FILE *out;
  const Hw3Result *result;
  bool continued[MAX_INDENT];
} CompactTree;

static void branch(CompactTree *tree, size_t depth, bool last) {
  for (size_t i = 0; i < depth && i < MAX_INDENT; ++i) {
    fputs(tree->continued[i] ? "│   " : "    ", tree->out);
  }
  if (depth < MAX_INDENT) {
    tree->continued[depth] = !last;
  } else if (depth > MAX_INDENT) {
    fprintf(tree->out, "…[%zu] ", depth);
  }
  fputs(last ? "└── " : "├── ", tree->out);
}

static void type_suffix(CompactTree *tree, const Node *node) {
  fputs(": ", tree->out);
  write_type(tree->out, hw3_type_of(tree->result, node));
}

static void declaration(CompactTree *tree, const Node *node) {
  fputs(node->as.var_def.name, tree->out);
  type_suffix(tree, node);
}

static void declarations(CompactTree *tree, const Node *node) {
  for (; node; node = node->next) {
    declaration(tree, node);
    if (node->next) {
      fputs(", ", tree->out);
    }
  }
}

/* Same binding order as the Funny parser. Equal precedence on the opposite
   side of associativity still needs parentheses to preserve the AST. */
enum { IMPLIES = 1, OR, AND, NOT, COMPARE, SUM, PRODUCT, NEGATE, ATOM };

static const struct {
  const char *text;
  int precedence;
} operators[] = {
    [OP_ADD] = {"+", SUM},          [OP_SUB] = {"-", SUM},
    [OP_MUL] = {"*", PRODUCT},      [OP_DIV] = {"/", PRODUCT},
    [OP_EQ] = {"==", COMPARE},      [OP_NE] = {"!=", COMPARE},
    [OP_LT] = {"<", COMPARE},       [OP_LE] = {"<=", COMPARE},
    [OP_GT] = {">", COMPARE},       [OP_GE] = {">=", COMPARE},
    [OP_AND] = {"and", AND},        [OP_OR] = {"or", OR},
    [OP_IMPLIES] = {"->", IMPLIES},
};

static int precedence(const Node *node) {
  switch (node->kind) {
  case NODE_BINARY:
  case NODE_COMPARE:
  case NODE_LOGICAL:
    return operators[node->as.binary.op].precedence;
  case NODE_NOT:
    return NOT;
  case NODE_UNARY:
    return NEGATE;
  default:
    return ATOM;
  }
}

static void expression(CompactTree *tree, const Node *node, int minimum) {
  FILE *out = tree->out;
  int binding = precedence(node);
  bool wrapped = binding < minimum;

  if (wrapped) {
    fputc('(', out);
  }
  switch (node->kind) {
  case NODE_INT:
    fputs(node->as.literal, out);
    break;
  case NODE_BOOL:
    fputs(node->as.boolean ? "true" : "false", out);
    break;
  case NODE_VAR:
    fputs(node->as.var, out);
    break;
  case NODE_CALL:
    fprintf(out, "%s(", node->as.call.name);
    for (const Node *arg = node->as.call.args; arg; arg = arg->next) {
      expression(tree, arg, 0);
      if (arg->next) {
        fputs(", ", out);
      }
    }
    fputc(')', out);
    break;
  case NODE_INDEX:
    expression(tree, node->as.index.array, ATOM);
    fputc('[', out);
    expression(tree, node->as.index.index, 0);
    fputc(']', out);
    break;
  case NODE_UNARY:
  case NODE_NOT:
    fputs(node->kind == NODE_NOT ? "not " : "-", out);
    expression(tree, node->as.unary.operand,
               binding + (node->kind == NODE_UNARY));
    break;
  case NODE_BINARY:
  case NODE_COMPARE:
  case NODE_LOGICAL: {
    Op op = node->as.binary.op;

    expression(tree, node->as.binary.left,
               binding + (op == OP_IMPLIES || node->kind == NODE_COMPARE));
    fprintf(out, " %s ", operators[op].text);
    expression(tree, node->as.binary.right, binding + (op != OP_IMPLIES));
    break;
  }
  case NODE_QUANTIFIER:
    fputs(node->as.quantifier.op == OP_FORALL ? "forall (" : "exists (", out);
    declaration(tree, node->as.quantifier.var);
    fputs(" | ", out);
    expression(tree, node->as.quantifier.body, 0);
    fputc(')', out);
    break;
  default:
    assert(!"expected a printable expression");
  }
  if (wrapped) {
    fputc(')', out);
  }
}

static void typed_expression(CompactTree *tree, const Node *node) {
  expression(tree, node, 0);
  type_suffix(tree, node);
}

static void predicate(CompactTree *tree, const char *label, const Node *node,
                      size_t depth, bool last) {
  branch(tree, depth, last);
  fputs(label, tree->out);
  typed_expression(tree, node);
  fputc('\n', tree->out);
}

static void assignment(CompactTree *tree, const Node *node) {
  const Node *value = node->as.assign.value;
  const Node *rhs = value;
  const char *name = node->as.assign.name;

  fputs(name, tree->out);
  /* Follow the update chain once, since its synthetic bases share prefixes. */
  while (rhs->kind == NODE_ARRAY_UPDATE) {
    fputc('[', tree->out);
    expression(tree, rhs->as.update.index, 0);
    fputc(']', tree->out);
    rhs = rhs->as.update.value;
  }
  fputs(" = ", tree->out);
  typed_expression(tree, rhs);
  if (rhs != value) {
    fprintf(tree->out, "  →  %s", name);
    type_suffix(tree, value);
  }
}

static void statement(CompactTree *tree, const Node *node, size_t depth,
                      bool last, const char *label);

static void body(CompactTree *tree, const Node *node, size_t depth) {
  if (node->kind != NODE_BLOCK) {
    statement(tree, node, depth, true, NULL);
    return;
  }
  const Node *item = node->as.block.statements;

  if (!item) {
    branch(tree, depth, true);
    fputs("{}\n", tree->out);
  }
  for (; item && !ferror(tree->out); item = item->next) {
    statement(tree, item, depth, !item->next, NULL);
  }
}

static void named_body(CompactTree *tree, const char *label, const Node *node,
                       size_t depth, bool last) {
  const Node *single =
      node->kind == NODE_BLOCK ? node->as.block.statements : node;

  if (single && !single->next && single->kind != NODE_BLOCK &&
      single->kind != NODE_IF && single->kind != NODE_WHILE) {
    statement(tree, single, depth, last, label);
  } else {
    branch(tree, depth, last);
    fprintf(tree->out, "%s\n", label);
    body(tree, node, depth + 1);
  }
}

static void statement(CompactTree *tree, const Node *node, size_t depth,
                      bool last, const char *label) {
  FILE *out = tree->out;

  branch(tree, depth, last);
  if (label) {
    fprintf(out, "%s → ", label);
  }
  switch (node->kind) {
  case NODE_ASSIGN:
    assignment(tree, node);
    break;
  case NODE_TUPLE_ASSIGN:
    for (const Node *target = node->as.tuple_assign.targets; target;
         target = target->next) {
      fputs(target->as.var, out);
      if (target->next) {
        fputs(", ", out);
      }
    }
    fputs(" = ", out);
    typed_expression(tree, node->as.tuple_assign.call);
    break;
  case NODE_IF:
    fputs("if ", out);
    typed_expression(tree, node->as.if_stmt.condition);
    fputc('\n', out);
    named_body(tree, "then", node->as.if_stmt.then_branch, depth + 1,
               !node->as.if_stmt.else_branch);
    if (node->as.if_stmt.else_branch) {
      named_body(tree, "else", node->as.if_stmt.else_branch, depth + 1, true);
    }
    return;
  case NODE_WHILE:
    fputs("while ", out);
    typed_expression(tree, node->as.while_stmt.condition);
    fputc('\n', out);
    if (node->as.while_stmt.invariant) {
      predicate(tree, "invariant ", node->as.while_stmt.invariant, depth + 1,
                false);
    }
    named_body(tree, "do", node->as.while_stmt.body, depth + 1, true);
    return;
  case NODE_BLOCK:
    fputs("Block\n", out);
    body(tree, node, depth + 1);
    return;
  case NODE_ASSERT:
  case NODE_ASSUME:
    fputs(node->kind == NODE_ASSERT ? "assert " : "assume ", out);
    typed_expression(tree, node->as.check.predicate);
    break;
  default:
    assert(!"expected a desugared statement");
  }
  fputc('\n', out);
}

static void function(CompactTree *tree, const Node *node) {
  FILE *out = tree->out;
  const Node *returns = node->as.function.returns;

  fprintf(out, "%s(", node->as.function.name);
  declarations(tree, node->as.function.params);
  fputs(") → ", out);
  if (returns->next) {
    fputc('(', out);
  }
  declarations(tree, returns);
  if (returns->next) {
    fputc(')', out);
  }
  fputc('\n', out);

  if (node->as.function.precondition) {
    predicate(tree, "requires ", node->as.function.precondition, 0, false);
  }
  if (node->as.function.postcondition) {
    predicate(tree, "ensures ", node->as.function.postcondition, 0, false);
  }
  if (node->as.function.locals) {
    branch(tree, 0, false);
    fputs("Locals\n", out);
    for (const Node *local = node->as.function.locals; local;
         local = local->next) {
      branch(tree, 1, !local->next);
      declaration(tree, local);
      fputc('\n', out);
    }
  }
  branch(tree, 0, true);
  fputs("Body\n", out);
  body(tree, node->as.function.body, 1);
}

void hw3_print_compact(FILE *output, const Hw3Result *result) {
  CompactTree tree = {.out = output, .result = result};

  for (const Node *item = result->module->as.module.items;
       item && !ferror(output); item = item->next) {
    if (item->kind == NODE_FORMULA) {
      fprintf(output, "%s(", item->as.formula.name);
      declarations(&tree, item->as.formula.params);
      fputs(") → bool\n", output);
      predicate(&tree, "", item->as.formula.body, 0, true);
    } else {
      function(&tree, item);
    }
    if (item->next) {
      fputc('\n', output);
    }
  }
}

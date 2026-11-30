#ifndef HW3_TYPES_H
#define HW3_TYPES_H

#include "hw3.h"

static inline const char *type_name(Hw3TypeKind kind) {
  static const char *const names[] = {[HW3_UNKNOWN] = "?",
                                      [HW3_INT] = "int",
                                      [HW3_INT_ARRAY] = "int[]",
                                      [HW3_BOOL] = "bool",
                                      [HW3_TUPLE] = "tuple"};

  return names[kind];
}

#endif

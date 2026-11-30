#include "pls_nav.h"
#include <assert.h>
#include <stddef.h>

int pls_nav_next(PlsGetFn get, void* ctx, int idx, int count, int dir) {
  assert(get != NULL && (dir == 1 || dir == -1));
  assert(count >= 0 && idx >= 0 && idx < count);
  for (int i = idx + dir; i >= 0 && i < count; i += dir) {   /* at most `count` steps */
    const PkMon* m = get(i, ctx);
    if (m != NULL && m->species != 0) return i;
  }
  return idx;
}

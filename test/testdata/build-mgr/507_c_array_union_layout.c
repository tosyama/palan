#include "507_c_array_union_layout.h"
struct FA fa_add(struct FA s, float d) { s.v[0] += d; s.v[1] += d; s.k += 1; return s; }
struct G g_add(struct G g, float d) { g.a[0].v[1] += d; return g; }
int ub_get(union UB u) { return u.lo * 10000 + u.wide; }

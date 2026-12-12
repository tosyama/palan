struct FA { float v[2]; int k; };
struct G { struct FA a[1]; };
union UB { unsigned lo : 3; unsigned wide : 12; char c; };
struct FA fa_add(struct FA s, float d);
struct G g_add(struct G g, float d);
int ub_get(union UB u);

#include "505_c_arg_spill.h"
float f2_sum(struct F2 a, struct F2 b, float k) { return a.x + a.y + b.x + b.y + k; }
float many(float a, float b, float c, float d, float e, float f, float g, float h,
           float i, float j, float k, float l, float m, float n, struct F2 s)
{ return a+b+c+d+e+f+g+h+i+j+k+l+m+n + s.x * 100 + s.y * 1000; }
long take(long a0, long a1, long a2, long a3, long a4, long a5, long a6, long a7,
          long a8, long a9, long a10, long a11, long a12, long a13, struct P* p)
{ return a0+a1+a2+a3+a4+a5+a6+a7+a8+a9+a10+a11+a12+a13 + p->a * 1000 + p->b * 100000; }

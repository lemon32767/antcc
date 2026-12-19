/* EXPECT:
7,8,wub=0
sz 1,8
a=9
wub=4
di?
*/

#include <stdio.h>

#define pickt(x)                                                \
   __builtin_choose_expr(                                       \
      __builtin_types_compatible_p(__typeof__(x), double), 'd', \
      __builtin_choose_expr(                                    \
         __builtin_types_compatible_p(__typeof__(x), int), 'i', '?'))
int
main(void) {
   _Static_assert(__builtin_types_compatible_p(int, const int), "t");
   _Static_assert(__builtin_types_compatible_p(int[], int[5]), "t");
   _Static_assert(!__builtin_types_compatible_p(int, char *), "t");
   _Static_assert(!__builtin_types_compatible_p(short *, short **), "t");
   typedef long lint;
   _Static_assert(__builtin_types_compatible_p(lint, long), "t");
   _Static_assert(!__builtin_types_compatible_p(enum {foo, bar}, enum {hot, dog}), "t");

   int a = 1;
   int wub = 0;
   printf("%d,", __builtin_choose_expr(1, 7, wub++));
   printf("%d,", __builtin_choose_expr(0, wub++, 8));
   printf("wub=%d\n", wub);
   printf("sz %d,", (int)sizeof(__builtin_choose_expr(1, (char)0, 0.0)));
   printf("%d\n", (int)sizeof(__builtin_choose_expr(0, (char)0, 0.0)));
   int *p = &__builtin_choose_expr(1, a, wub);
   *p = 9;
   printf("a=%d\n", a);
   __builtin_choose_expr(0, a, wub) = 4;
   printf("wub=%d\n", wub);
   printf("%c%c%c\n", pickt(1.0), pickt(1), pickt(main));
}

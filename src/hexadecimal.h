#ifndef LITRYN_HEXADECIMAL_H
#define LITRYN_HEXADECIMAL_H

/* A hexadecimal digit's value, its letter a capital or a small one; -1 for any other byte. */
static inline int litryn_hexadecimal(int c)
{
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}

#endif

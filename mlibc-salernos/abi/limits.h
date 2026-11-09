#ifndef _ABIBITS_LIMITS_H
#define _ABIBITS_LIMITS_H

#define IOV_MAX 256
#define LOGIN_NAME_MAX 256
#define HOST_NAME_MAX 64
#define NAME_MAX 255
#define OPEN_MAX 96

// The kernel rejects paths of PATH_MAX bytes or more (NUL included)
#undef PATH_MAX
#define PATH_MAX 256

#endif /*_ABIBITS_LIMITS_H */

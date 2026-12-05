#ifndef UTIL_H
#define UTIL_H

/*
 * Open file at given path w/ O_DIRECT flag, if supported.
 */
int open_direct_fallback(const char *src_path);

#endif /* UTIL_H */

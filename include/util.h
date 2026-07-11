#pragma once

/*
 * Open file at given path w/ O_DIRECT flag, if supported.
 */
int open_direct_fallback(const char *src_path);

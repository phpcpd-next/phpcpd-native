#ifndef PHPCPD_MD5_H
#define PHPCPD_MD5_H

#include <stddef.h>
#include <stdint.h>

/* Compute the raw 16-byte MD5 digest of [data, data+len) into out[16]. */
void md5(const unsigned char *data, size_t len, unsigned char out[16]);

#endif /* PHPCPD_MD5_H */

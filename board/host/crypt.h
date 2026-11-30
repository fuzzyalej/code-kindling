/* Minimal <crypt.h> shim (libxcrypt API subset) for hosts that have the
 * libcrypt.so.1 runtime but not the libcrypt/libxcrypt development package.
 * Installed into $(HOST_DIR)/include only when the host lacks crypt.h; see
 * external.mk.  Used by Buildroot's host-mkpasswd. */
#ifndef KINDLING_CRYPT_SHIM_H
#define KINDLING_CRYPT_SHIM_H
#ifdef __cplusplus
extern "C" {
#endif
char *crypt(const char *phrase, const char *setting);
char *crypt_gensalt(const char *prefix, unsigned long count,
                    const char *rbytes, int nrbytes);
#ifdef __cplusplus
}
#endif
#endif

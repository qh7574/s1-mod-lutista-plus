/* Lutista+ (DC-S1 V2.40) VFS Directory Enumeration & Extended File I/O ABI. */
#ifndef S1_FS_ABI_H
#define S1_FS_ABI_H

#include <stdint.h>

#define S1_FS_NAME_MAX     64u
#define S1_FS_ATTR_DIR     0x10u
#define S1_FS_ATTR_HIDDEN  0x02u
#define S1_FS_ATTR_SYSTEM  0x04u

#define S1_FS_SEEK_SET     0u
#define S1_FS_SEEK_CUR     1u
#define S1_FS_SEEK_END     2u

typedef struct S1DirEntry {
    char     name[S1_FS_NAME_MAX];
    uint64_t size;
    uint32_t attr;
} S1DirEntry;

/* Return non-zero to continue enumeration, 0 to stop early. */
typedef int (*s1_dir_cb_fn)(const S1DirEntry *ent, void *ctx);

int      s1_fs_dir_list(const char *dir_path, s1_dir_cb_fn cb, void *ctx);
int      s1_fs_mkdir(const char *dir_path);
int      s1_fs_file_exists(const char *path);
int      s1_fs_dir_exists(const char *dir_path);
int      s1_fs_unlink(const char *path);
int64_t  s1_fs_vfs_seek64(void *handle_28b, int64_t offset, uint32_t whence);
int64_t  s1_fs_vfs_size64(void *handle_28b);

#endif /* S1_FS_ABI_H */

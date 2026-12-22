#ifndef _VCHROOT_EXPAND_H
#define _VCHROOT_EXPAND_H

#ifndef TEST
#	include <darling/emulation/conversion/duct_errno.h>
#endif

#define VCHROOT_FOLLOW	1

// Set by vchroot_expand() when the result lies in the read-only system root.
#define VCHROOT_SYSTEM_ROOT	0x100

struct vchroot_expand_args
{
	char path[4096]; // contains evaluated path on return
	unsigned int flags;
	int dfd; // base directory when path is relative
};

struct vchroot_fdpath_args
{
	int fd;
	char* path;
	unsigned int maxlen;
};

struct vchroot_unexpand_args
{
	char path[4096];
};

int vchroot_expand(struct vchroot_expand_args* args);
int vchroot_unexpand(struct vchroot_unexpand_args* args);
int vchroot_fdpath(struct vchroot_fdpath_args* args);

// For calls that modify the file system at an expanded path: the system root is read-only, as the
// sealed system volume of macOS is. Evaluates to 0 or -LINUX_EROFS.
#define vchroot_expand_writable(args) (((args)->flags & VCHROOT_SYSTEM_ROOT) ? -LINUX_EROFS : 0)

#endif // _VCHROOT_EXPAND_H


#include "name_equivalence.h"
#ifdef TEST
#	include "../../include/linux_premigration/vchroot_expand.h"
#	include <unistd.h>
#	include <sys/stat.h>
#	include <sys/syscall.h>
#	include <stdio.h>
#	include <stdbool.h>
#	include <stdlib.h>
#	include <string.h>
#	include <errno.h>
#	include <dirent.h>
#	include <fcntl.h>

#	define LINUX_SYSCALL(...) ({ int __rv = syscall(__VA_ARGS__); if (__rv == -1) __rv = -errno; __rv; })
#	define LINUX_ENOENT ENOENT
#	define LINUX_ELOOP ELOOP
#	define LINUX_ENAMETOOLONG ENAMETOOLONG
#	define LINUX_EROFS EROFS

#	define LINUX_S_IFMT S_IFMT
#	define LINUX_S_IFLNK S_IFLNK

#	define LINUX_O_RDONLY O_RDONLY

#	define __simple_sprintf sprintf
#	define linux_dirent64 dirent
typedef struct stat stat_t;
#else
#	include <darling/emulation/linux_premigration/vchroot_expand.h>
#	include <stdbool.h>
#   include <stddef.h>

#	include <darling/emulation/xnu_syscall/bsd/impl/fcntl/open.h>
#	include <darling/emulation/common/base.h>
#	include <darling/emulation/other/mach/lkm.h>
#	include <darling/emulation/linux_premigration/linux-syscalls/linux.h>
#	include <darling/emulation/common/simple.h>
#	include <darling/emulation/conversion/dirent/getdirentries.h>
#	include <darling/emulation/conversion/errno.h>
#	include <darling/emulation/conversion/fcntl/open.h>
#	include <darling/emulation/conversion/duct_errno.h>
#	include <darling/emulation/conversion/stat/common.h>
#	include <darling/emulation/xnu_syscall/bsd/impl/dirent/getdirentries.h>
#	include <darling/emulation/conversion/common_at.h>

#include <darlingserver/rpc.h>

typedef struct linux_stat stat_t;

extern __SIZE_TYPE__ strlen(const char* s);
extern char* strcpy(char* dest, const char* src);
extern int strcmp(const char* str1, const char* str2);
extern int strncmp(const char* str1, const char* str2, __SIZE_TYPE__ n);
extern char *strchr(const char *s, int c);
extern char *strrchr(const char *s, int c);
extern void *memcpy(void *dest, const void *src, __SIZE_TYPE__ n);
extern void* memmove(void* dest, const void* src, __SIZE_TYPE__ n);
extern int memcmp(const void* dest, const void* src, __SIZE_TYPE__ n);

#define LINUX_S_IFMT 00170000
#define LINUX_S_IFLNK 0120000

#endif

#include <darlingserver/firmlinks.h>

// Guest paths are resolved one component at a time, in guest terms: ".." drops the last component
// of the guest path, and a symbolic link's target is resolved against the guest root. After each
// component, the guest path is mapped to the host path of the root that holds it (see
// darlingserver/firmlinks.h): the system root (Darling's install tree) or the data root (the
// prefix). /Volumes/SystemRoot switches to host paths, where links are resolved against the host's
// root and ".." from the host's root leads back to the guest's /Volumes.

static bool next_component(const char* from, const char** end);

static char prefix_path[4096] = {0}; // the data root; MUST NOT end with '/'
static int prefix_path_len = -1;
static char system_path[4096] = {0}; // the system root; MUST NOT end with '/'
static int system_path_len = -1;

static const char EXIT_PATH[] = DARLING_FIRMLINK_EXIT_PATH;

#ifndef TEST
#ifdef VARIANT_DYLD
#define icase_enabled false
#else
#define icase_enabled true
#endif

#else
static bool icase_enabled = true;
#endif

static const int MAX_SYMLINK_DEPTH = 10;

static bool is_exit_path(const char* name)
{
	return name[0] == '/' && darling_firmlink_has_prefix(name + 1, EXIT_PATH + 1, true) && strlen(name) == sizeof(EXIT_PATH) - 1;
}

struct context
{
	// Whether `name` is a host path (reached through /Volumes/SystemRoot) rather than a guest path.
	bool host;

	// The resolved path so far, normalized ("" for the root, otherwise "/a/b").
	char name[4096];
	int name_len;

	// The host path of `name`.
	char current_path[4096];
	int current_path_len;
	bool system;

	int symlink_depth;
	bool unknown_component;
	bool follow;
};

static int vchroot_run(const char* path, struct context* ctxt);

#ifndef TEST
VISIBLE
#endif
int __darling_vchroot(int dfd)
{
	int rv;

#ifndef TEST
	rv = errno_linux_to_bsd(dserver_rpc_vchroot(dfd));
	if (rv != 0)
		return rv;
#endif

	char buf[50];

	__simple_sprintf(buf, "/proc/self/fd/%d", dfd);

	#if defined(__NR_readlink)
		rv = LINUX_SYSCALL(__NR_readlink, buf, prefix_path, sizeof(prefix_path) - 1);
	#else
		rv = LINUX_SYSCALL(__NR_readlinkat, LINUX_AT_FDCWD, buf, prefix_path, sizeof(prefix_path) - 1);
	#endif
	prefix_path[rv] = '\0';
	prefix_path_len = rv;

	return 0;
}

#ifndef TEST
VISIBLE
int __darling_vchroot_expand(const char* path, char* out)
{
	struct vchroot_expand_args a = {
		.dfd = -100,
		.flags = 0
	};

	strcpy(a.path, path);

	int rv = vchroot_expand(&a);

	strcpy(out, a.path);
	return rv;
}

// Names the host path `path` as a guest path, in `out` (4096 bytes).
VISIBLE
int __darling_vchroot_unexpand(const char* path, char* out)
{
	struct vchroot_unexpand_args a;

	if (strlen(path) >= sizeof(a.path))
		return -LINUX_ENAMETOOLONG;
	strcpy(a.path, path);

	int rv = vchroot_unexpand(&a);
	if (rv == 0)
		strcpy(out, a.path);
	return rv;
}
#endif

static void init_vchroot_path(void)
{
#ifndef TEST
	uint64_t tmp_len;
	int code;

	if (prefix_path_len == -1) {
		code = dserver_rpc_vchroot_path(prefix_path, sizeof(prefix_path), &tmp_len);
		if (code < 0 || tmp_len >= sizeof(prefix_path)) {
			__simple_kprintf("Failed to get vchroot path: %d\n", code);
			__simple_abort();
		}
		prefix_path_len = (int)tmp_len;
	}

	if (system_path_len == -1) {
		code = dserver_rpc_vchroot_system_path(system_path, sizeof(system_path), &tmp_len);
		if (code < 0 || tmp_len >= sizeof(system_path)) {
			__simple_kprintf("Failed to get the system root path: %d\n", code);
			__simple_abort();
		}
		system_path_len = (int)tmp_len;
	}
#endif
}

// Recomputes the host path of `ctxt->name`.
static int update_host_path(struct context* ctxt)
{
	const char* root = "";
	int root_len = 0;

	ctxt->system = false;
	if (!ctxt->host)
	{
		if (darling_firmlink_root_of(ctxt->name, true) == DARLING_FIRMLINK_SYSTEM)
		{
			root = system_path;
			root_len = system_path_len;
			ctxt->system = true;
		}
		else
		{
			root = prefix_path;
			root_len = prefix_path_len;
		}
	}

	if (root_len + ctxt->name_len + 1 > (int) sizeof(ctxt->current_path))
		return -LINUX_ENAMETOOLONG;

	memcpy(ctxt->current_path, root, root_len);
	memcpy(ctxt->current_path + root_len, ctxt->name, ctxt->name_len + 1);
	ctxt->current_path_len = root_len + ctxt->name_len;
	return 0;
}

static int set_name(struct context* ctxt, bool host, const char* name)
{
	int len = strlen(name);

	// "/" is kept as "", so that appending a component always adds a slash
	if (len == 1 && name[0] == '/')
		len = 0;
	if (len + 1 > (int) sizeof(ctxt->name))
		return -LINUX_ENAMETOOLONG;

	ctxt->host = host;
	memmove(ctxt->name, name, len);
	ctxt->name[len] = '\0';
	ctxt->name_len = len;
	return update_host_path(ctxt);
}

// Without a prefix (a process that has not entered one yet), guest paths are host paths.
static bool have_prefix(void)
{
	return prefix_path_len > 0;
}

int vchroot_expand(struct vchroot_expand_args* args)
{
	struct context ctxt;
	int rv;

	init_vchroot_path();

	args->flags &= ~VCHROOT_SYSTEM_ROOT;
	ctxt.unknown_component = false;
	ctxt.symlink_depth = 0;
	ctxt.follow = !!(args->flags & VCHROOT_FOLLOW);

	const char* input_path = args->path;

	if (*input_path == '\0')
		return -LINUX_ENOENT;

	if (*input_path != '/')
	{
		char buf[50];
		char base[4096];

		if (args->dfd != -100)
			__simple_sprintf(buf, "/proc/self/fd/%d", args->dfd);
		else
			strcpy(buf, "/proc/self/cwd");

		#if defined(__NR_readlink)
			rv = LINUX_SYSCALL(__NR_readlink, buf, base, sizeof(base) - 1);
		#else
			rv = LINUX_SYSCALL(__NR_readlinkat, LINUX_AT_FDCWD, buf, base, sizeof(base) - 1);
		#endif

		if (rv < 0)
			return rv;
		base[rv] = '\0';

		// Name the base directory in guest terms, unless it is outside both roots.
		char guest[4096];
		if (!darling_firmlink_unexpand(base, prefix_path, have_prefix() ? prefix_path_len : 0, system_path, system_path_len, guest, sizeof(guest)))
			return -LINUX_ENAMETOOLONG;

		const char* exit_rest;
		if (!have_prefix() || (darling_firmlink_below(guest, EXIT_PATH, sizeof(EXIT_PATH) - 1, &exit_rest) && base[0] == '/'))
			rv = set_name(&ctxt, true, base);
		else
			rv = set_name(&ctxt, false, guest);
		if (rv != 0)
			return rv;
	}
	else
	{
		rv = set_name(&ctxt, !have_prefix(), "/");
		if (rv != 0)
			return rv;
	}

	rv = vchroot_run(input_path, &ctxt);
	if (ctxt.current_path_len > 0)
		strcpy(args->path, ctxt.current_path);
	else
		strcpy(args->path, "/");

	if (ctxt.system)
		args->flags |= VCHROOT_SYSTEM_ROOT;

	return rv;
}

static int lstat_path(const char* path, stat_t* st)
{
	// struct linux_stat has the stat64 layout on i386, so
	// prefer lstat64 there; the older lstat fills a smaller
	// struct and st_mode would be read from the wrong offset.
	#if defined(__NR_lstat64)
		return LINUX_SYSCALL(__NR_lstat64, path, st);
	#elif defined(__NR_lstat)
		return LINUX_SYSCALL(__NR_lstat, path, st);
	#else
		#if __NR_newfstatat
			return LINUX_SYSCALL(__NR_newfstatat, LINUX_AT_FDCWD, path, st, LINUX_AT_SYMLINK_NOFOLLOW);
		#else
			return LINUX_SYSCALL(__NR_fstatat64, LINUX_AT_FDCWD, path, st, LINUX_AT_SYMLINK_NOFOLLOW);
		#endif
	#endif
}

// Looks for a name in the directory of the last component of `ctxt->current_path` that is the same
// to a case- and normalization-insensitive file system, as APFS is (see name_equivalence.c), and
// uses the name as stored. Returns whether one was found.
static bool find_equivalent_name(struct context* ctxt)
{
	// current_path ends with name, so both end with the same last component.
	const int name_start = strrchr(ctxt->name, '/') - ctxt->name;
	const char* wanted = ctxt->name + name_start + 1;
	char* slash = strrchr(ctxt->current_path, '/');
	bool found = false;

	*slash = '\0';
	#if defined(__NR_open)
		int dfd = LINUX_SYSCALL(__NR_open, (slash > ctxt->current_path) ? ctxt->current_path : "/", LINUX_O_RDONLY);
	#else
		int dfd = LINUX_SYSCALL(__NR_openat, LINUX_AT_FDCWD, (slash > ctxt->current_path) ? ctxt->current_path : "/", LINUX_O_RDONLY);
	#endif
	*slash = '/';

	if (dfd < 0)
		return false;

	char dirents[4096]; // buffer space for struct linux_dirent64 entries
	int len;

	while (!found && (len = LINUX_SYSCALL(__NR_getdents64, dfd, dirents, sizeof(dirents))) > 0)
	{
		int pos = 0;

		while (pos < len)
		{
			struct linux_dirent64* de = (struct linux_dirent64*) &dirents[pos];

			// Canonically equivalent names can differ in length.
			if (darling_names_equivalent(de->d_name, wanted) && name_start + 1 + strlen(de->d_name) + 1 <= sizeof(ctxt->name))
			{
				strcpy(ctxt->name + name_start + 1, de->d_name);
				ctxt->name_len = strlen(ctxt->name);
				found = update_host_path(ctxt) == 0;
				break;
			}
			pos += de->d_reclen;
		}
	}

	LINUX_SYSCALL(__NR_close, dfd);
	return found;
}

static void drop_last_component(struct context* ctxt)
{
	while (ctxt->name_len > 0 && ctxt->name[ctxt->name_len - 1] != '/')
		ctxt->name_len--;
	if (ctxt->name_len > 0)
		ctxt->name_len--;
	ctxt->name[ctxt->name_len] = '\0';
}

static int vchroot_run(const char* input_path, struct context* ctxt)
{
	int rv;

	if (ctxt->symlink_depth > MAX_SYMLINK_DEPTH)
		return -LINUX_ELOOP;

	if (*input_path == '/')
	{
		rv = set_name(ctxt, ctxt->host, "/");
		if (rv != 0)
			return rv;
		input_path++;
	}

	const char* end;
	while (next_component(input_path, &end))
	{
		const unsigned int len = end - input_path;

		if ((len == 1 && input_path[0] == '.') || len == 0) // . or nothing (//)
		{
			// nothing to do
		}
		else if (len == 2 && input_path[0] == '.' && input_path[1] == '.') // ..
		{
			// ".." from the host's root returns to the guest's /Volumes, where it was entered
			if (ctxt->host && ctxt->name_len == 0 && have_prefix())
				rv = set_name(ctxt, false, "/Volumes");
			else
			{
				drop_last_component(ctxt);
				rv = update_host_path(ctxt);
			}
			if (rv != 0)
				return rv;
		}
		else
		{
			if (ctxt->name_len + len + 2 > sizeof(ctxt->name))
				return -LINUX_ENAMETOOLONG;

			// Append the component
			const int prev_name_len = ctxt->name_len;

			ctxt->name[ctxt->name_len++] = '/';
			memcpy(ctxt->name + ctxt->name_len, input_path, len);
			ctxt->name_len += len;
			ctxt->name[ctxt->name_len] = '\0';

			rv = update_host_path(ctxt);
			if (rv != 0)
				return rv;

			// Only analyze the last path component if we haven't had an unresolvent ENOENT before
			if (!ctxt->unknown_component)
			{
				stat_t st;
				int status = lstat_path(ctxt->current_path, &st);

				if (icase_enabled && status == -LINUX_ENOENT)
				{
					if (find_equivalent_name(ctxt))
						status = lstat_path(ctxt->current_path, &st);
					else
						ctxt->unknown_component = true;
				}

				if (status == 0 && (st.st_mode & LINUX_S_IFMT) == LINUX_S_IFLNK && (ctxt->follow || *end))
				{
					// Follow symlink if follow is true or if we haven't reached the end of the input path yet
					char link[512];

					#if defined(__NR_readlink)
						rv = LINUX_SYSCALL(__NR_readlink, ctxt->current_path, link, sizeof(link) - 1);
					#else
						rv = LINUX_SYSCALL(__NR_readlinkat, LINUX_AT_FDCWD, ctxt->current_path, link, sizeof(link) - 1);
					#endif

					if (rv < 0)
						return rv;

					link[rv] = '\0';

					// https://github.com/darlinghq/darling/issues/916
					// Special procfs hack due to the presence of broken symlinks in /proc/xxx/fd/ used to
					// point to sockets, pipes or anonymous inodes.
					if ((strncmp(ctxt->name, "/proc/", 6) == 0 || strncmp(ctxt->current_path, "/proc/", 6) == 0) && strchr(link, ':') != 0)
						goto ignore_symlink;

					// The link replaces the last component. An absolute target is resolved against the
					// root the link was found under: the guest's, or the host's past /Volumes/SystemRoot
					// (e.g. /etc/resolv.conf -> /run/...). Under the guest's /proc, which is Linux's procfs,
					// links name host paths.
					ctxt->name_len = prev_name_len;
					ctxt->name[ctxt->name_len] = '\0';
					rv = update_host_path(ctxt);
					if (rv != 0)
						return rv;

					if (link[0] == '/' && !ctxt->host && have_prefix() && (strncmp(ctxt->name, "/proc/", 6) == 0 || strcmp(ctxt->name, "/proc") == 0))
						ctxt->host = true;

					const bool orig_follow = ctxt->follow;

					ctxt->follow = true;
					ctxt->symlink_depth++;

					rv = vchroot_run(link, ctxt);

					ctxt->symlink_depth--;
					ctxt->follow = orig_follow;

					if (rv != 0)
						return rv;
				}
			}

ignore_symlink:

			if (!ctxt->host && is_exit_path(ctxt->name))
			{
				// Switch to the real system root
				rv = set_name(ctxt, true, "/");
				if (rv != 0)
					return rv;
			}
		}

		// Move on to the next component
		input_path = end;
		while (*input_path == '/')
			input_path++;
	}

	return 0;
}

static bool next_component(const char* from, const char** end)
{
	const char* pos = from;
	while (*pos != '/' && *pos)
		pos++;
	*end = pos;
	return *from;
}

int vchroot_fdpath(struct vchroot_fdpath_args* args)
{
	init_vchroot_path();

	char buf[50];
	char link[4096];

	__simple_sprintf(buf, "/proc/self/fd/%d", args->fd);

	#if defined(__NR_readlink)
		int rv = LINUX_SYSCALL(__NR_readlink, buf, link, sizeof(link) - 1);
	#else
		int rv = LINUX_SYSCALL(__NR_readlinkat, LINUX_AT_FDCWD, buf, link, sizeof(link) - 1);
	#endif
	if (rv < 0)
		return rv;

	// readlink does not report truncation separately. Never return a partial
	// path as a valid guest path when the input buffer may have filled.
	if ((unsigned int)rv >= sizeof(link) - 1)
		return -LINUX_ENAMETOOLONG;
	link[rv] = '\0';

	if (!darling_firmlink_unexpand(link, prefix_path, have_prefix() ? prefix_path_len : 0, system_path, system_path_len, args->path, args->maxlen))
		return -LINUX_ENAMETOOLONG;

	return 0;
}

int vchroot_unexpand(struct vchroot_unexpand_args* args)
{
	init_vchroot_path();

	if (!darling_firmlink_unexpand(args->path, prefix_path, have_prefix() ? prefix_path_len : 0, system_path, system_path_len, args->path, sizeof(args->path)))
		return -LINUX_ENAMETOOLONG;

	return 0;
}

/**
 * This file is part of Darling.
 *
 * Copyright (C) 2026 Lubos Dolezel
 *
 * Darling is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Darling is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Darling.  If not, see <http://www.gnu.org/licenses/>.
 */

// Tests guest path mapping across the system and data roots. See vchroot-firmlinks.md.

#define TEST
#include "../src/libsystem_kernel/emulation/src/linux_premigration/name_equivalence.c"
#include "../src/libsystem_kernel/emulation/src/linux_premigration/vchroot_userspace.c"

static int failures;
static char top[4096];
static char data_root[4096];
static char sys_root[4096];

// Expands a leading "D" in `path` to the data root, "S" to the system root, "T" to `top` and "X" to
// /Volumes/SystemRoot followed by the expansion of the rest.
static const char* host(const char* path)
{
	static char buf[4096];

	if (path[0] == 'X')
	{
		char rest[4096];
		strcpy(rest, host(path + 1));
		snprintf(buf, sizeof(buf), "/Volumes/SystemRoot%s", rest);
	}
	else if (path[0] == 'D')
		snprintf(buf, sizeof(buf), "%s%s", data_root, path + 1);
	else if (path[0] == 'S')
		snprintf(buf, sizeof(buf), "%s%s", sys_root, path + 1);
	else if (path[0] == 'T')
		snprintf(buf, sizeof(buf), "%s%s", top, path + 1);
	else
		snprintf(buf, sizeof(buf), "%s", path);
	return buf;
}

static void expect_expand(const char* guest, unsigned flags, const char* want, bool want_system)
{
	struct vchroot_expand_args args = { .flags = flags, .dfd = -100 };
	char expected[4096];

	strcpy(expected, host(want));
	strcpy(args.path, guest);

	int rv = vchroot_expand(&args);
	bool system = (args.flags & VCHROOT_SYSTEM_ROOT) != 0;

	if (rv != 0 || strcmp(args.path, expected) != 0 || system != want_system)
	{
		printf("FAIL expand %s: rv %d, %s (system %d), want %s (system %d)\n", guest, rv, args.path, system, expected, want_system);
		failures++;
	}
}

static void expect_unexpand(const char* path, const char* want)
{
	struct vchroot_unexpand_args args;
	char expected[4096];

	strcpy(args.path, host(path));
	strcpy(expected, host(want));

	int rv = vchroot_unexpand(&args);
	if (rv != 0 || strcmp(args.path, expected) != 0)
	{
		printf("FAIL unexpand %s: rv %d, %s, want %s\n", host(path), rv, args.path, expected);
		failures++;
	}
}

static void expect_fdpath(const char* path, const char* want)
{
	char buf[4096];
	struct vchroot_fdpath_args args = { .path = buf, .maxlen = sizeof(buf) };

	args.fd = open(host(path), O_RDONLY);

	int rv = vchroot_fdpath(&args);
	if (rv != 0 || strcmp(buf, want) != 0)
	{
		printf("FAIL fdpath %s: rv %d, %s, want %s\n", path, rv, buf, want);
		failures++;
	}
	close(args.fd);
}

static void make(const char* path, bool dir)
{
	char buf[4096];
	strcpy(buf, host(path));

	for (char* p = buf + strlen(top) + 1; *p; p++)
	{
		if (*p == '/')
		{
			*p = '\0';
			mkdir(buf, 0755);
			*p = '/';
		}
	}
	if (dir)
		mkdir(buf, 0755);
	else
		close(open(buf, O_CREAT | O_WRONLY, 0644));
}

static void link_to(const char* target, const char* path)
{
	symlink(target, host(path));
}

static void enter(const char* dir)
{
	if (chdir(host(dir)) != 0)
	{
		printf("FAIL chdir %s\n", host(dir));
		failures++;
	}
}

int main(void)
{
	strcpy(top, "/tmp/vchroot-firmlinks-XXXXXX");
	if (!mkdtemp(top))
		return 1;
	snprintf(data_root, sizeof(data_root), "%s/prefix", top);
	snprintf(sys_root, sizeof(sys_root), "%s/system", top);

	make("S/System/Library/Frameworks/", true);
	make("S/usr/bin/tool", false);
	make("S/usr/lib/", true);
	make("S/usr/share/", true);
	make("S/usr/local/", true);
	make("S/bin/", true);
	make("S/sbin/", true);
	make("S/Users/", true);
	make("D/System/", true);
	make("D/usr/local/share/", true);
	make("D/usr/bin/", true);
	make("D/Users/u/file", false);
	make("D/Volumes/", true);
	make("D/private/var/db/", true);
	make("T/outside/", true);
	link_to("/usr/bin", "D/Users/u/tools");
	link_to("/Users/u", "S/usr/share/home");
	link_to("../../Users/u", "S/usr/lib/up");
	link_to("private/var", "D/var");
	link_to("/usr", "D/Users/u/usr");

	int dfd = open(data_root, O_RDONLY | O_DIRECTORY);
	__darling_vchroot(dfd);
	close(dfd);
	strcpy(system_path, sys_root);
	system_path_len = strlen(sys_root);

	// Each root by its entries
	expect_expand("/", 0, "D", false);
	expect_expand("/Users/u/file", 0, "D/Users/u/file", false);
	expect_expand("/System/Library/Frameworks", 0, "S/System/Library/Frameworks", true);
	expect_expand("/usr/bin/tool", 0, "S/usr/bin/tool", true);
	expect_expand("/usr", 0, "S/usr", true);
	expect_expand("/bin", 0, "S/bin", true);
	expect_expand("/usr/local/share", 0, "D/usr/local/share", false);
	expect_expand("/usr/local", 0, "D/usr/local", false);
	expect_expand("/usrx", 0, "D/usrx", false);
	expect_expand("/System/Library/Missing/new", 0, "S/System/Library/Missing/new", true);
	expect_expand("/var/db", 0, "D/private/var/db", false);

	// Case-insensitive names, in the tables and on disk
	expect_expand("/SYSTEM/library/frameworks", 0, "S/System/Library/Frameworks", true);
	expect_expand("/USR/LOCAL/Share", 0, "D/usr/local/share", false);
	expect_expand("/users/U/FILE", 0, "D/Users/u/file", false);

	// ".." across the boundary
	expect_expand("/usr/..", 0, "D", false);
	expect_expand("/usr/local/..", 0, "S/usr", true);
	expect_expand("/usr/bin/../local/share", 0, "D/usr/local/share", false);
	expect_expand("/Users/u/../../usr/bin", 0, "S/usr/bin", true);
	expect_expand("/../../System/..", 0, "D", false);

	// Symbolic links from one root into the other
	expect_expand("/Users/u/tools/tool", 0, "S/usr/bin/tool", true);
	expect_expand("/Users/u/tools", VCHROOT_FOLLOW, "S/usr/bin", true);
	expect_expand("/Users/u/tools", 0, "D/Users/u/tools", false);
	expect_expand("/usr/share/home/file", 0, "D/Users/u/file", false);
	expect_expand("/usr/lib/up/file", 0, "D/Users/u/file", false);
	expect_expand("/Users/u/usr/local/share", 0, "D/usr/local/share", false);

	// The host's root
	expect_expand("/Volumes/SystemRoot", 0, "/", false);
	char via_exit[4096];
	strcpy(via_exit, host("XS/usr/bin"));
	expect_expand(via_exit, 0, "S/usr/bin", false);
	expect_expand("/volumes/systemroot/..", 0, "D/Volumes", false);

	// Relative paths from a working directory in either root, or outside both
	enter("S/usr/bin");
	expect_expand("tool", 0, "S/usr/bin/tool", true);
	expect_expand("../local/share", 0, "D/usr/local/share", false);
	enter("D/Users/u");
	expect_expand("../../usr/bin", 0, "S/usr/bin", true);
	expect_expand("tools/tool", 0, "S/usr/bin/tool", true);
	enter("T/outside");
	expect_expand("x", 0, "T/outside/x", false);
	expect_expand("../system/usr", 0, "S/usr", false);

	// Host paths back to guest paths
	expect_unexpand("S/usr/bin/tool", "/usr/bin/tool");
	expect_unexpand("S/System", "/System");
	expect_unexpand("D", "/");
	expect_unexpand("D/Users/u", "/Users/u");
	expect_unexpand("D/usr/local/share", "/usr/local/share");
	expect_unexpand("S", "XS");
	expect_unexpand("S/usr/local", "XS/usr/local");
	expect_unexpand("S/Users", "XS/Users");
	expect_unexpand("D/usr/bin", "XD/usr/bin");
	expect_unexpand("D/System", "XD/System");
	expect_unexpand("T/outside", "XT/outside");
	expect_unexpand("/etc/hostname", "/Volumes/SystemRoot/etc/hostname");

	expect_fdpath("S/usr/bin/tool", "/usr/bin/tool");
	expect_fdpath("D/Users/u/file", "/Users/u/file");

	// The read-only system root
	struct vchroot_expand_args args = { .flags = 0, .dfd = -100 };
	strcpy(args.path, "/usr/bin/new");
	vchroot_expand(&args);
	if (vchroot_expand_writable(&args) != -EROFS)
	{
		printf("FAIL /usr/bin/new is writable\n");
		failures++;
	}
	strcpy(args.path, "/usr/local/new");
	vchroot_expand(&args);
	if (vchroot_expand_writable(&args) != 0)
	{
		printf("FAIL /usr/local/new is read-only\n");
		failures++;
	}

	char cmd[4200];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", top);
	system(cmd);

	if (failures)
		return 1;
	printf("PASS vchroot firmlinks\n");
	return 0;
}

#include <switch.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "nx2_platform.h"


/* (SPV3's installer opens folders from the folder above, openat and the
rest, which Newlib does not have. A descriptor's path is remembered when it
is opened, so a name relative to it can be opened by path. open and close
are linked with --wrap so those paths are recorded.) */
#define FD_PATHS 64
#define FD_PATH_SIZE 1200

static pthread_mutex_t fd_path_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { int fd; char path[FD_PATH_SIZE]; } fd_paths[FD_PATHS];

int __real_open(const char *path, int flags, ...);
static int path_is_absolute(const char *path);
int __real_close(int fd);

static void remember_fd_path(int fd, const char *path)
{
	int index, slot = -1;
	struct stat st;
	char stored[FD_PATH_SIZE];
	char cwd[FD_PATH_SIZE];

	if (fd < 0 || !path)
		return;
	/* (only a folder is opened from, so only folders are remembered) */
	if (fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode))
		return;
	if (path_is_absolute(path))
		snprintf(stored, sizeof(stored), "%s", path);
	else if (getcwd(cwd, sizeof(cwd)))
		snprintf(stored, sizeof(stored), "%s/%s", cwd, path);
	else
		snprintf(stored, sizeof(stored), "%s", path);
	pthread_mutex_lock(&fd_path_lock);
	for (index = 0; index < FD_PATHS; index++)
	{
		if (fd_paths[index].fd == fd && fd_paths[index].path[0])
		{
			slot = index;
			break;
		}
		if (slot < 0 && !fd_paths[index].path[0])
			slot = index;
	}
	if (slot >= 0)
	{
		fd_paths[slot].fd = fd;
		snprintf(fd_paths[slot].path, sizeof(fd_paths[slot].path), "%s", stored);
	}
	pthread_mutex_unlock(&fd_path_lock);
}

static void forget_fd_path_locked(int fd)
{
	int index;

	for (index = 0; index < FD_PATHS; index++)
		if (fd_paths[index].path[0] && fd_paths[index].fd == fd)
			fd_paths[index].path[0] = 0;
}

int __wrap_open(const char *path, int flags, ...)
{
	mode_t mode = 0;
	int fd;

	if (flags & O_CREAT)
	{
		va_list arguments;

		va_start(arguments, flags);
		mode = (mode_t)va_arg(arguments, int);
		va_end(arguments);
	}
	fd = __real_open(path, flags, mode);
	if (fd >= 0)
		remember_fd_path(fd, path);
	return fd;
}

int __wrap_close(int fd)
{
	int result;

	/* (the record goes with the descriptor, before another thread can open
	and be given the same number) */
	pthread_mutex_lock(&fd_path_lock);
	result = __real_close(fd);
	if (result == 0)
		forget_fd_path_locked(fd);
	pthread_mutex_unlock(&fd_path_lock);
	return result;
}

static int path_is_absolute(const char *path)
{
	return path[0] == '/' || strchr(path, ':') != NULL;
}

/* the path a directory-relative call names, or -1 with errno set */
static int resolve_at(int dirfd, const char *path, char *out, size_t size)
{
	int index, found = 0;

	if (!path)
	{
		errno = EFAULT;
		return -1;
	}
	if (dirfd == AT_FDCWD || path_is_absolute(path))
	{
		if (snprintf(out, size, "%s", path) >= (int)size)
		{
			errno = ENAMETOOLONG;
			return -1;
		}
		return 0;
	}
	pthread_mutex_lock(&fd_path_lock);
	for (index = 0; index < FD_PATHS; index++)
	{
		if (fd_paths[index].path[0] && fd_paths[index].fd == dirfd)
		{
			if (snprintf(out, size, "%s/%s", fd_paths[index].path, path) >= (int)size)
			{
				pthread_mutex_unlock(&fd_path_lock);
				errno = ENAMETOOLONG;
				return -1;
			}
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&fd_path_lock);
	if (!found)
	{
		errno = ENOSYS;
		return -1;
	}
	return 0;
}

static pthread_mutex_t seek_lock = PTHREAD_MUTEX_INITIALIZER;

static ssize_t positioned_io(int fd, void *buffer, size_t count, off_t offset, int write_mode)
{
	ssize_t result = -1;
	int saved_errno;
	pthread_mutex_lock(&seek_lock);
	off_t previous = lseek(fd, 0, SEEK_CUR);
	if (previous != (off_t)-1 && lseek(fd, offset, SEEK_SET) != (off_t)-1)
	{
		result = write_mode ? write(fd, buffer, count) : read(fd, buffer, count);
		saved_errno = errno;
		if (lseek(fd, previous, SEEK_SET) == (off_t)-1)
			result = -1;
		else
			errno = saved_errno;
	}
	pthread_mutex_unlock(&seek_lock);
	return result;
}

ssize_t pread(int fd, void *buffer, size_t count, off_t offset)
{
	return positioned_io(fd, buffer, count, offset, 0);
}

ssize_t pwrite(int fd, const void *buffer, size_t count, off_t offset)
{
	return positioned_io(fd, (void *)buffer, count, offset, 1);
}

long sysconf(int name)
{
	switch (name)
	{
	case _SC_PAGESIZE: return 4096;
	case _SC_PHYS_PAGES: return (long)(heapGetTotalSize() / 4096);
	case _SC_AVPHYS_PAGES: return (long)(heapGetFreeSize() / 4096);
	case _SC_NPROCESSORS_ONLN: { int c = nx2CoreCount(); return c > 0 ? c : 6; }
	default: errno = EINVAL; return -1;
	}
}

int getrusage(int who, struct rusage *usage)
{
	(void)who;
	if (!usage) { errno = EFAULT; return -1; }
	memset(usage, 0, sizeof(*usage));
	return 0;
}

int clock_nanosleep(clockid_t clock_id, int flags, const struct timespec *request, struct timespec *remaining)
{
	if (flags & TIMER_ABSTIME)
	{
		struct timespec now, delta;
		if (clock_gettime(clock_id, &now) != 0) return errno;
		delta.tv_sec = request->tv_sec - now.tv_sec;
		delta.tv_nsec = request->tv_nsec - now.tv_nsec;
		if (delta.tv_nsec < 0) { delta.tv_nsec += 1000000000; --delta.tv_sec; }
		if (delta.tv_sec < 0) return 0;
		return nanosleep(&delta, NULL) == 0 ? 0 : errno;
	}
	return nanosleep(request, remaining) == 0 ? 0 : errno;
}

int pause(void)
{
	struct timespec delay = { 0, 1000000 };
	nanosleep(&delay, NULL);
	errno = EINTR;
	return -1;
}

int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags)
{
	(void)dirfd; (void)path; (void)times; (void)flags;
	return 0;
}

/* (the game's directory-relative file calls, posix_files.c: Newlib has no
*at calls, so only a path from the current directory or an absolute one) */
int mkdirat(int dirfd, const char *path, mode_t mode)
{
	char resolved[FD_PATH_SIZE];

	if (resolve_at(dirfd, path, resolved, sizeof(resolved)) != 0)
		return -1;
	return mkdir(resolved, mode);
}

int fstatat(int dirfd, const char *path, struct stat *st, int flags)
{
	char resolved[FD_PATH_SIZE];

	if (resolve_at(dirfd, path, resolved, sizeof(resolved)) != 0)
		return -1;
	return (flags & AT_SYMLINK_NOFOLLOW) ? lstat(resolved, st) : stat(resolved, st);
}

int openat(int dirfd, const char *path, int flags, ...)
{
	char resolved[FD_PATH_SIZE];
	mode_t mode = 0;
	struct stat st;
	int fd;

	if (flags & O_CREAT)
	{
		va_list arguments;

		va_start(arguments, flags);
		mode = (mode_t)va_arg(arguments, int);
		va_end(arguments);
	}
	if (resolve_at(dirfd, path, resolved, sizeof(resolved)) != 0)
		return -1;
	if ((flags & O_NOFOLLOW) && lstat(resolved, &st) == 0 && S_ISLNK(st.st_mode))
	{
		errno = ELOOP;
		return -1;
	}
	fd = __real_open(resolved, flags, mode);
	if (fd >= 0)
		remember_fd_path(fd, resolved);
	return fd;
}

int unlinkat(int dirfd, const char *path, int flags)
{
	char resolved[FD_PATH_SIZE];

	if (resolve_at(dirfd, path, resolved, sizeof(resolved)) != 0)
		return -1;
	return (flags & AT_REMOVEDIR) ? rmdir(resolved) : unlink(resolved);
}

/* (the console's rename will not replace a file, where POSIX's does: a file
in the way is deleted first, as the Switch host's renameat does) */
int renameat(int old_dirfd, const char *old_path, int new_dirfd, const char *new_path)
{
	char from[FD_PATH_SIZE], to[FD_PATH_SIZE];
	struct stat old_information, new_information;
	int result;

	if (resolve_at(old_dirfd, old_path, from, sizeof(from)) != 0)
		return -1;
	if (resolve_at(new_dirfd, new_path, to, sizeof(to)) != 0)
		return -1;
	result = rename(from, to);
	if (result != 0 && errno == EEXIST && stat(from, &old_information) == 0 && S_ISREG(old_information.st_mode) &&
		stat(to, &new_information) == 0 && S_ISREG(new_information.st_mode) &&
		unlink(to) == 0)
	{
		result = rename(from, to);
	}
	return result;
}

int backtrace(void **buffer, int size)
{
	(void)buffer; (void)size;
	return 0;
}

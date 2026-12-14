// SPDX-License-Identifier: GPL-2.0-or-later
/* Filesystem context-based mount syscalls (fsopen/fsconfig/fsmount/fspick).
 *
 * Self-contained Linux 4.19 backport wrapping vfs_kern_mount() / do_remount_sb()
 * for trees without fs_context.c (4.19.325-cip121).
 */

#include <linux/fs.h>
#include <linux/mount.h>
#include <linux/file.h>
#include <linux/anon_inodes.h>
#include <linux/namei.h>
#include <linux/security.h>
#include <linux/syscalls.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/nsproxy.h>
#include <linux/user_namespace.h>
#include <uapi/linux/mount.h>
#include "mount.h"
#include "internal.h"

enum legacy_fc_phase {
	LEGACY_PHASE_CREATE,
	LEGACY_PHASE_RECONFIGURE,
	LEGACY_PHASE_CREATED,
	LEGACY_PHASE_MOUNTED,
	LEGACY_PHASE_FAILED,
};

struct legacy_fs_context {
	struct mutex		lock;
	struct file_system_type	*fs_type;
	struct dentry		*root;
	struct vfsmount		*mnt;
	char			*source;
	char			*legacy_data;
	size_t			data_size;
	unsigned int		sb_flags;
	enum legacy_fc_phase	phase;
};

static void put_legacy_fc(struct legacy_fs_context *fc)
{
	if (!fc)
		return;
	if (fc->mnt)
		mntput(fc->mnt);
	if (fc->root)
		dput(fc->root);
	if (fc->fs_type)
		put_filesystem(fc->fs_type);
	kfree(fc->source);
	kfree(fc->legacy_data);
	kfree(fc);
}

static ssize_t fscontext_read(struct file *file,
			      char __user *_buf, size_t len, loff_t *pos)
{
	return 0;
}

static int fscontext_release(struct inode *inode, struct file *file)
{
	struct legacy_fs_context *fc = file->private_data;

	put_legacy_fc(fc);
	return 0;
}

const struct file_operations fscontext_fops = {
	.read		= fscontext_read,
	.release	= fscontext_release,
	.llseek		= noop_llseek,
};

static int detached_mnt_release(struct inode *inode, struct file *file)
{
	struct vfsmount *mnt = file->private_data;

	if (mnt)
		mntput(mnt);
	return 0;
}

const struct file_operations detached_mnt_fops = {
	.release	= detached_mnt_release,
	.llseek		= noop_llseek,
};

/*
 * Retrieve the detached vfsmount from a mount fd.  Returns NULL if the
 * file is not a detached mount fd.  The caller must call mntput() on the
 * returned mount when done.
 */
struct vfsmount *lookup_detached_mnt(struct file *file)
{
	struct vfsmount *mnt;

	if (file->f_op != &detached_mnt_fops)
		return NULL;
	mnt = file->private_data;
	if (mnt)
		mntget(mnt);
	return mnt;
}
EXPORT_SYMBOL(lookup_detached_mnt);

static int legacy_append_opt(struct legacy_fs_context *fc,
			     const char *key, const char *val)
{
	size_t klen = strlen(key);
	size_t vlen = val ? strlen(val) : 0;
	size_t need = (fc->data_size ? 1 : 0) + klen + (val ? 1 + vlen : 0);

	if (fc->data_size + need >= PAGE_SIZE)
		return -ENAMETOOLONG;

	if (!fc->legacy_data) {
		fc->legacy_data = kzalloc(PAGE_SIZE, GFP_KERNEL);
		if (!fc->legacy_data)
			return -ENOMEM;
	}

	if (fc->data_size)
		fc->legacy_data[fc->data_size++] = ',';
	memcpy(fc->legacy_data + fc->data_size, key, klen);
	fc->data_size += klen;
	if (val) {
		fc->legacy_data[fc->data_size++] = '=';
		memcpy(fc->legacy_data + fc->data_size, val, vlen);
		fc->data_size += vlen;
	}
	fc->legacy_data[fc->data_size] = '\0';
	return 0;
}

static int legacy_parse_flag_or_string(struct legacy_fs_context *fc,
				       const char *key, const char *val)
{
	if (!val) {
		if (!strcmp(key, "ro")) {
			fc->sb_flags |= SB_RDONLY;
			return 0;
		} else if (!strcmp(key, "rw")) {
			fc->sb_flags &= ~SB_RDONLY;
			return 0;
		} else if (!strcmp(key, "sync")) {
			fc->sb_flags |= SB_SYNCHRONOUS;
			return 0;
		} else if (!strcmp(key, "dirsync")) {
			fc->sb_flags |= SB_DIRSYNC;
			return 0;
		} else if (!strcmp(key, "silent")) {
			fc->sb_flags |= SB_SILENT;
			return 0;
		} else if (!strcmp(key, "posixacl")) {
			fc->sb_flags |= SB_POSIXACL;
			return 0;
		} else if (!strcmp(key, "lazytime")) {
			fc->sb_flags |= SB_LAZYTIME;
			return 0;
		} else if (!strcmp(key, "nolazytime")) {
			fc->sb_flags &= ~SB_LAZYTIME;
			return 0;
		}
	} else if (!strcmp(key, "source")) {
		char *dup = kstrdup(val, GFP_KERNEL);

		if (!dup)
			return -ENOMEM;
		kfree(fc->source);
		fc->source = dup;
		return 0;
	}

	return legacy_append_opt(fc, key, val);
}

SYSCALL_DEFINE2(fsopen, const char __user *, fs_name, unsigned int, flags)
{
	struct file_system_type *fs_type;
	struct legacy_fs_context *fc;
	const char *name;
	int fd;

	if (!ns_capable(current->nsproxy->mnt_ns->user_ns, CAP_SYS_ADMIN))
		return -EPERM;

	if (flags & ~FSOPEN_CLOEXEC)
		return -EINVAL;

	name = strndup_user(fs_name, PAGE_SIZE);
	if (IS_ERR(name))
		return PTR_ERR(name);

	fs_type = get_fs_type(name);
	kfree(name);
	if (!fs_type)
		return -ENODEV;

	fc = kzalloc(sizeof(*fc), GFP_KERNEL);
	if (!fc) {
		put_filesystem(fs_type);
		return -ENOMEM;
	}

	mutex_init(&fc->lock);
	fc->fs_type = fs_type;
	fc->phase = LEGACY_PHASE_CREATE;

	fd = anon_inode_getfd("[fscontext]", &fscontext_fops, fc,
			      O_RDWR | (flags & FSOPEN_CLOEXEC ? O_CLOEXEC : 0));
	if (fd < 0)
		put_legacy_fc(fc);
	return fd;
}

SYSCALL_DEFINE5(fsconfig, int, fd, unsigned int, cmd,
		const char __user *, _key,
		const void __user *, _value, int, aux)
{
	struct legacy_fs_context *fc;
	struct fd f;
	char *key = NULL;
	char *val = NULL;
	int ret = 0;

	if (fd < 0)
		return -EINVAL;

	switch (cmd) {
	case FSCONFIG_SET_FLAG:
		if (!_key || _value || aux)
			return -EINVAL;
		break;
	case FSCONFIG_SET_STRING:
		if (!_key || !_value || aux)
			return -EINVAL;
		break;
	case FSCONFIG_SET_BINARY:
		if (!_key || !_value || aux <= 0 || aux > 1024 * 1024)
			return -EINVAL;
		break;
	case FSCONFIG_SET_PATH:
	case FSCONFIG_SET_PATH_EMPTY:
		if (!_key || !_value || (aux != AT_FDCWD && aux < 0))
			return -EINVAL;
		break;
	case FSCONFIG_SET_FD:
		if (!_key || _value || aux < 0)
			return -EINVAL;
		break;
	case FSCONFIG_CMD_CREATE:
	case FSCONFIG_CMD_RECONFIGURE:
		if (_key || _value || aux)
			return -EINVAL;
		break;
	default:
		return -EOPNOTSUPP;
	}

	if (_key) {
		key = strndup_user(_key, 256);
		if (IS_ERR(key))
			return PTR_ERR(key);
	}

	if (cmd == FSCONFIG_SET_STRING) {
		val = strndup_user(_value, PAGE_SIZE);
		if (IS_ERR(val)) {
			kfree(key);
			return PTR_ERR(val);
		}
	}

	f = fdget(fd);
	if (!f.file) {
		ret = -EBADF;
		goto out_free;
	}
	if (f.file->f_op != &fscontext_fops) {
		ret = -EINVAL;
		goto out_f;
	}

	fc = f.file->private_data;
	mutex_lock(&fc->lock);

	switch (cmd) {
	case FSCONFIG_SET_FLAG:
	case FSCONFIG_SET_STRING:
		if (fc->phase != LEGACY_PHASE_CREATE &&
		    fc->phase != LEGACY_PHASE_RECONFIGURE) {
			ret = -EBUSY;
			break;
		}
		ret = legacy_parse_flag_or_string(fc, key, val);
		break;

	case FSCONFIG_CMD_CREATE:
		if (fc->phase != LEGACY_PHASE_CREATE) {
			ret = -EBUSY;
			break;
		}
		fc->mnt = vfs_kern_mount(fc->fs_type, fc->sb_flags,
					 fc->source ? fc->source : fc->fs_type->name,
					 fc->legacy_data);
		if (IS_ERR(fc->mnt)) {
			ret = PTR_ERR(fc->mnt);
			fc->mnt = NULL;
			fc->phase = LEGACY_PHASE_FAILED;
		} else {
			fc->phase = LEGACY_PHASE_CREATED;
			ret = 0;
		}
		break;

	case FSCONFIG_CMD_RECONFIGURE:
		if (fc->phase != LEGACY_PHASE_RECONFIGURE || !fc->root) {
			ret = -EBUSY;
			break;
		}
		down_write(&fc->root->d_sb->s_umount);
		ret = do_remount_sb(fc->root->d_sb, fc->sb_flags,
				    fc->legacy_data, 0);
		up_write(&fc->root->d_sb->s_umount);
		break;

	default:
		ret = -EOPNOTSUPP;
		break;
	}

	mutex_unlock(&fc->lock);
out_f:
	fdput(f);
out_free:
	kfree(val);
	kfree(key);
	return ret;
}

SYSCALL_DEFINE3(fsmount, int, fs_fd, unsigned int, flags,
		unsigned int, attr_flags)
{
	struct legacy_fs_context *fc;
	struct vfsmount *mnt;
	struct fd f;
	unsigned int mnt_flags = 0;
	int ret;

	if (!ns_capable(current->nsproxy->mnt_ns->user_ns, CAP_SYS_ADMIN))
		return -EPERM;

	if ((flags & ~(FSMOUNT_CLOEXEC)) != 0)
		return -EINVAL;

	if (attr_flags & ~(MOUNT_ATTR_RDONLY |
			   MOUNT_ATTR_NOSUID |
			   MOUNT_ATTR_NODEV |
			   MOUNT_ATTR_NOEXEC |
			   MOUNT_ATTR__ATIME |
			   MOUNT_ATTR_NODIRATIME))
		return -EINVAL;

	if (attr_flags & MOUNT_ATTR_RDONLY)
		mnt_flags |= MNT_READONLY;
	if (attr_flags & MOUNT_ATTR_NOSUID)
		mnt_flags |= MNT_NOSUID;
	if (attr_flags & MOUNT_ATTR_NODEV)
		mnt_flags |= MNT_NODEV;
	if (attr_flags & MOUNT_ATTR_NOEXEC)
		mnt_flags |= MNT_NOEXEC;
	if (attr_flags & MOUNT_ATTR_NODIRATIME)
		mnt_flags |= MNT_NODIRATIME;

	switch (attr_flags & MOUNT_ATTR__ATIME) {
	case MOUNT_ATTR_RELATIME:
		mnt_flags |= MNT_RELATIME;
		break;
	case MOUNT_ATTR_NOATIME:
		mnt_flags |= MNT_NOATIME;
		break;
	case MOUNT_ATTR_STRICTATIME:
		break;
	default:
		return -EINVAL;
	}

	f = fdget(fs_fd);
	if (!f.file)
		return -EBADF;
	if (f.file->f_op != &fscontext_fops) {
		ret = -EINVAL;
		goto out_f;
	}

	fc = f.file->private_data;
	mutex_lock(&fc->lock);
	if (fc->phase != LEGACY_PHASE_CREATED || !fc->mnt) {
		mutex_unlock(&fc->lock);
		ret = -EBUSY;
		goto out_f;
	}

	mnt = fc->mnt;
	fc->mnt = NULL;
	fc->phase = LEGACY_PHASE_MOUNTED;
	mutex_unlock(&fc->lock);

	mnt->mnt_flags |= mnt_flags;

	ret = anon_inode_getfd("[mount]", &detached_mnt_fops, mnt,
			       O_RDWR | (flags & FSMOUNT_CLOEXEC ? O_CLOEXEC : 0));
	if (ret < 0)
		mntput(mnt);
out_f:
	fdput(f);
	return ret;
}

SYSCALL_DEFINE3(fspick, int, dfd, const char __user *, path, unsigned int, flags)
{
	struct legacy_fs_context *fc;
	struct path target;
	unsigned int lookup_flags;
	int ret;

	if (!ns_capable(current->nsproxy->mnt_ns->user_ns, CAP_SYS_ADMIN))
		return -EPERM;

	if ((flags & ~(FSPICK_CLOEXEC |
		       FSPICK_SYMLINK_NOFOLLOW |
		       FSPICK_NO_AUTOMOUNT |
		       FSPICK_EMPTY_PATH)) != 0)
		return -EINVAL;

	lookup_flags = LOOKUP_FOLLOW | LOOKUP_AUTOMOUNT;
	if (flags & FSPICK_SYMLINK_NOFOLLOW)
		lookup_flags &= ~LOOKUP_FOLLOW;
	if (flags & FSPICK_NO_AUTOMOUNT)
		lookup_flags &= ~LOOKUP_AUTOMOUNT;
	if (flags & FSPICK_EMPTY_PATH)
		lookup_flags |= LOOKUP_EMPTY;

	ret = user_path_at(dfd, path, lookup_flags, &target);
	if (ret < 0)
		return ret;

	fc = kzalloc(sizeof(*fc), GFP_KERNEL);
	if (!fc) {
		path_put(&target);
		return -ENOMEM;
	}

	mutex_init(&fc->lock);
	fc->root = dget(target.dentry);
	fc->sb_flags = target.dentry->d_sb->s_flags;
	fc->phase = LEGACY_PHASE_RECONFIGURE;
	path_put(&target);

	ret = anon_inode_getfd("[fscontext]", &fscontext_fops, fc,
			       O_RDWR | (flags & FSPICK_CLOEXEC ? O_CLOEXEC : 0));
	if (ret < 0)
		put_legacy_fc(fc);
	return ret;
}

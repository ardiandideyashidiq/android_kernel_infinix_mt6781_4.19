// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/namei.h>
#include <linux/fsnotify_backend.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/rculist.h>
#include <linux/task_work.h>
#include <linux/version.h>
#include "klog.h" // IWYU pragma: keep
#include "compat/kernel_compat.h"
#include "manager/throne_tracker.h"
#include "runtime/ksud_boot.h"

#define MASK_SYSTEM (FS_CREATE | FS_MOVE | FS_EVENT_ON_CHILD)
#define MASK_ADB (FS_CLOSE_WRITE | FS_MOVE | FS_DELETE | FS_EVENT_ON_CHILD)

struct watch_dir {
	const char *path;
	u32 mask;
	struct path kpath;
	struct inode *inode;
	struct fsnotify_mark *mark;
};

static struct fsnotify_group *g;

static void ksu_track_throne_tw_func(struct callback_head *cb)
{
	kfree(cb);
	if (current->flags & PF_EXITING)
		return;
	track_throne(false);
}

static void ksu_defer_track_throne(void)
{
	struct callback_head *cb;

	if (!(current->flags & PF_KTHREAD)) {
		cb = kzalloc(sizeof(*cb), GFP_KERNEL);
		if (cb) {
			cb->func = ksu_track_throne_tw_func;
			if (!task_work_add(current, cb, TWA_RESUME))
				return;
			kfree(cb);
		}
	}
	pr_warn("defer track_throne failed, run it inline\n");
	track_throne(false);
}

static int ksu_handle_event(struct fsnotify_group *group, struct inode *inode,
			    u32 mask, const void *data, int data_type,
			    const unsigned char *file_name, u32 cookie,
			    struct fsnotify_iter_info *iter_info)
{
	if (!file_name)
		return 0;
	if (mask & FS_ISDIR)
		return 0;
	if (strlen(file_name) == 13 && !memcmp(file_name, "packages.list", 13)) {
		if (mask & (FS_CREATE | FS_MOVED_TO)) {
			pr_info("packages.list detected: %d\n", mask);
			ksu_defer_track_throne();
		}
	}
	if (strlen(file_name) == 4 && !memcmp(file_name, "ksud", 4)) {
		if (mask & (FS_CLOSE_WRITE | FS_MOVED_TO))
			ksu_set_ksud_present(true);
		else if (mask & (FS_DELETE | FS_MOVED_FROM))
			ksu_set_ksud_present(false);
	}
	return 0;
}

static void m_free(struct fsnotify_mark *m)
{
	kfree(m);
}

static const struct fsnotify_ops ksu_ops = {
	.handle_event = ksu_handle_event,
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 12, 0)
	.free_mark = m_free,
#endif
};

static int add_mark_on_inode(struct inode *inode, u32 mask,
			     struct fsnotify_mark **out)
{
	struct fsnotify_mark *m;

	m = kzalloc(sizeof(*m), GFP_KERNEL);
	if (!m)
		return -ENOMEM;

	fsnotify_init_mark(m, g);
	m->mask = mask;

	if (fsnotify_add_inode_mark(m, inode, 0)) {
		fsnotify_put_mark(m);
		return -EINVAL;
	}
	*out = m;
	return 0;
}

static int watch_one_dir(struct watch_dir *wd)
{
	int ret = kern_path(wd->path, LOOKUP_FOLLOW, &wd->kpath);
	if (ret) {
		pr_info("path not ready: %s (%d)\n", wd->path, ret);
		return ret;
	}
	wd->inode = d_inode(wd->kpath.dentry);
	ihold(wd->inode);

	ret = add_mark_on_inode(wd->inode, wd->mask, &wd->mark);
	if (ret) {
		pr_err("Add mark failed for %s (%d)\n", wd->path, ret);
		path_put(&wd->kpath);
		iput(wd->inode);
		wd->inode = NULL;
		return ret;
	}
	pr_info("watching %s\n", wd->path);
	return 0;
}

static void unwatch_one_dir(struct watch_dir *wd)
{
	if (wd->mark) {
		fsnotify_destroy_mark(wd->mark, g);
		fsnotify_put_mark(wd->mark);
		wd->mark = NULL;
	}
	if (wd->inode) {
		iput(wd->inode);
		wd->inode = NULL;
	}
	if (wd->kpath.dentry) {
		path_put(&wd->kpath);
		memset(&wd->kpath, 0, sizeof(wd->kpath));
	}
}

static struct watch_dir g_watch = { .path = "/data/system",
				    .mask = MASK_SYSTEM };
static struct watch_dir g_adb_watch = { .path = "/data/adb",
					.mask = MASK_ADB };

int ksu_observer_init(void)
{
	g = fsnotify_alloc_group(&ksu_ops);
	if (IS_ERR(g))
		return PTR_ERR(g);

	watch_one_dir(&g_watch);
	watch_one_dir(&g_adb_watch);
	pr_info("observer init done\n");
	return 0;
}

void __exit ksu_observer_exit(void)
{
	if (IS_ERR_OR_NULL(g))
		return;
	unwatch_one_dir(&g_adb_watch);
	unwatch_one_dir(&g_watch);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 12, 0)
	/* Native teardown drains delayed mark destruction before module exit. */
	fsnotify_destroy_group(g);
#else
	fsnotify_put_group(g);
#endif
	g = NULL;
	pr_info("observer exit done\n");
}

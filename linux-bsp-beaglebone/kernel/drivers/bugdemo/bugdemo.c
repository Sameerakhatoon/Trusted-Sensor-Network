// SPDX-License-Identifier: GPL-2.0-only
/*
 * bugdemo: planted bugs to show what the kernel's checkers report on this
 * target (DBG-K-03). Never built into production images.
 *
 *   echo 1 > /sys/kernel/debug/bugdemo/oob        heap out-of-bounds write
 *   echo 1 > /sys/kernel/debug/bugdemo/uaf        use after free
 *   echo 1 > /sys/kernel/debug/bugdemo/abba       AB-BA lock inversion
 *   echo 1 > /sys/kernel/debug/bugdemo/oops       NULL dereference (an oops
 *                                                 to decode, DBG-K-06)
 *
 * Each trigger runs once per write. KASAN reports the first two, lockdep
 * the third (it needs both orders to have been seen, so the two orders are
 * taken one after the other, never actually deadlocking).
 */
#include <linux/debugfs.h>
#include <linux/compiler.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>

static struct dentry *bugdemo_dir;
static DEFINE_MUTEX(lock_a);
static DEFINE_MUTEX(lock_b);

/* noinline so the reports name these functions */
static noinline void bugdemo_oob(void)
{
	char *p = kmalloc(16, GFP_KERNEL);

	if (!p)
		return;
	pr_info("bugdemo: writing one byte past a 16-byte allocation\n");
	p[16] = 'x';   /* KASAN: slab-out-of-bounds */
	kfree(p);
}

static noinline void bugdemo_uaf(void)
{
	char *p = kmalloc(32, GFP_KERNEL);

	if (!p)
		return;
	kfree(p);
	pr_info("bugdemo: reading freed memory\n");
	pr_info("bugdemo: read %d\n", READ_ONCE(p[4]));   /* KASAN: use-after-free */
}

static int take_ab(void *unused)
{
	mutex_lock(&lock_a);
	fsleep(10 * USEC_PER_MSEC);
	mutex_lock(&lock_b);
	mutex_unlock(&lock_b);
	mutex_unlock(&lock_a);
	return 0;
}

static int take_ba(void *unused)
{
	mutex_lock(&lock_b);
	fsleep(10 * USEC_PER_MSEC);
	mutex_lock(&lock_a);   /* lockdep: possible circular locking dependency */
	mutex_unlock(&lock_a);
	mutex_unlock(&lock_b);
	return 0;
}

static noinline void bugdemo_abba(void)
{
	/* one after the other: lockdep sees both orders without a deadlock */
	take_ab(NULL);
	take_ba(NULL);
}

static noinline void bugdemo_oops(void)
{
	int *p = NULL;

	OPTIMIZER_HIDE_VAR(p);	/* keep the compiler from proving it is NULL */
	pr_info("bugdemo: dereferencing NULL\n");
	*p = 1;
}

static ssize_t trigger(struct file *f, const char __user *buf, size_t n, loff_t *pos)
{
	void (*fn)(void) = f->f_inode->i_private;

	fn();
	return n;
}

static const struct file_operations trigger_fops = {
	.owner = THIS_MODULE,
	.write = trigger,
};

static int __init bugdemo_init(void)
{
	bugdemo_dir = debugfs_create_dir("bugdemo", NULL);
	debugfs_create_file("oob", 0200, bugdemo_dir, bugdemo_oob, &trigger_fops);
	debugfs_create_file("uaf", 0200, bugdemo_dir, bugdemo_uaf, &trigger_fops);
	debugfs_create_file("abba", 0200, bugdemo_dir, bugdemo_abba, &trigger_fops);
	debugfs_create_file("oops", 0200, bugdemo_dir, bugdemo_oops, &trigger_fops);
	pr_info("bugdemo: loaded; triggers in /sys/kernel/debug/bugdemo\n");
	return 0;
}

static void __exit bugdemo_exit(void)
{
	debugfs_remove_recursive(bugdemo_dir);
}

module_init(bugdemo_init);
module_exit(bugdemo_exit);
MODULE_DESCRIPTION("Planted bugs for KASAN, lockdep and oops decoding demos");
MODULE_LICENSE("GPL");

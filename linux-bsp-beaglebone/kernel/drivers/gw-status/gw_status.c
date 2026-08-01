// SPDX-License-Identifier: GPL-2.0-only
/*
 * gw-status: gateway status LED and button, a teaching driver for the
 * kernel-user ABI (sysfs, poll, ioctl, uevents) in one place.
 *
 * A product would use leds-gpio with LED triggers and gpio-keys with a
 * user-space daemon; this driver exists to show the interfaces (ADR-10).
 *
 * LED: an hrtimer steps the pattern; the GPIO is written from a work item
 * so GPIO controllers that sleep (gpio-sim under QEMU, I2C expanders) work
 * as well as the BeagleBone's gpio-omap.
 *
 * Button: both edges interrupt; the hard part only (re)schedules a 20 ms
 * debounce work unless the controller debounces in hardware. Releases are
 * classified as short (< 1 s) or long (>= 3 s) presses, queued in a
 * 16-entry kfifo (oldest dropped when full), and a long press also sends a
 * KOBJ_CHANGE uevent with GW_BUTTON=long and notifies last_event pollers.
 */
#include <linux/compat.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/hrtimer.h>
#include <linux/interrupt.h>
#include <linux/kfifo.h>
#include <linux/kref.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/property.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include "gw_status.h"

#define GW_FIFO_LEN		16
#define GW_DEBOUNCE_MS_DEFAULT	20
#define GW_SHORT_MAX_MS		1000
#define GW_LONG_MIN_MS		3000

/**
 * struct gw_status - driver state
 * @misc: the /dev/gw-status character device
 * @dev: the platform device, for logging
 * @led: LED GPIO (output, active high on the BeagleBone)
 * @btn: button GPIO (input, active low)
 * @btn_irq: interrupt of the button GPIO
 * @led_timer: steps the LED pattern
 * @led_work: writes the LED GPIO from process context
 * @led_value: the value the work item writes
 * @step: position within the current pattern
 * @debounce: settles the button before it is sampled
 * @debounce_ms: software debounce, 0 when the controller debounces
 * @fifo: queued button events
 * @fifo_lock: protects @fifo, @dropped and @seq
 * @wq: readers waiting for events
 * @cfg_lock: serialises pattern changes and statistics
 * @pattern: current LED pattern
 * @pressed: debounced button state
 * @pressed_at: when the current press started
 * @press_count: completed presses
 * @dropped: events lost because the fifo was full
 * @seq: sequence number of the last event
 * @last_event: type of the last event, 0 if none
 * @gone: set on removal so sleeping readers return
 * @ref: one reference for the bound device, one per open file
 */
struct gw_status {
	struct kref ref;
	struct miscdevice misc;
	struct device *dev;
	struct gpio_desc *led;
	struct gpio_desc *btn;
	int btn_irq;
	struct hrtimer led_timer;
	struct work_struct led_work;
	int led_value;
	unsigned int step;
	struct delayed_work debounce;
	unsigned int debounce_ms;
	DECLARE_KFIFO(fifo, struct gw_status_event, GW_FIFO_LEN);
	spinlock_t fifo_lock; /* @fifo, @dropped, @seq; IRQ-safe */
	wait_queue_head_t wq;
	struct mutex cfg_lock; /* @pattern, @press_count, @gone */
	u32 pattern;
	bool pressed;
	ktime_t pressed_at;
	u32 press_count;
	u32 dropped;
	u32 seq;
	u32 last_event;
	bool gone;
};

static const char *const gw_pattern_names[GW_PAT_COUNT] = {
	[GW_PAT_OFF] = "off",
	[GW_PAT_ON] = "on",
	[GW_PAT_SLOW] = "slow",
	[GW_PAT_FAST] = "fast",
	[GW_PAT_HEARTBEAT] = "heartbeat",
};

/* on/off durations in ms, repeating; a 0 entry ends the cycle */
static const unsigned int gw_slow[] = { 500, 500, 0 };
static const unsigned int gw_fast[] = { 125, 125, 0 };
static const unsigned int gw_heartbeat[] = { 100, 100, 100, 700, 0 };

static const unsigned int *gw_steps(u32 pattern)
{
	switch (pattern) {
	case GW_PAT_SLOW:
		return gw_slow;
	case GW_PAT_FAST:
		return gw_fast;
	case GW_PAT_HEARTBEAT:
		return gw_heartbeat;
	default:
		return NULL;
	}
}

static void gw_led_work(struct work_struct *work)
{
	struct gw_status *gs = container_of(work, struct gw_status, led_work);

	gpiod_set_value_cansleep(gs->led, READ_ONCE(gs->led_value));
}

static enum hrtimer_restart gw_led_tick(struct hrtimer *t)
{
	struct gw_status *gs = container_of(t, struct gw_status, led_timer);
	const unsigned int *steps = gw_steps(READ_ONCE(gs->pattern));
	unsigned int ms;

	if (!steps)
		return HRTIMER_NORESTART;
	if (!steps[gs->step])
		gs->step = 0;
	ms = steps[gs->step];
	/* even steps are "on", odd steps "off" */
	WRITE_ONCE(gs->led_value, !(gs->step & 1));
	schedule_work(&gs->led_work);
	gs->step++;
	hrtimer_forward_now(t, ms_to_ktime(ms));
	return HRTIMER_RESTART;
}

/* Caller holds cfg_lock. */
static void gw_set_pattern(struct gw_status *gs, u32 pattern)
{
	hrtimer_cancel(&gs->led_timer);
	WRITE_ONCE(gs->pattern, pattern);
	gs->step = 0;
	if (gw_steps(pattern)) {
		hrtimer_start(&gs->led_timer, 0, HRTIMER_MODE_REL);
	} else {
		WRITE_ONCE(gs->led_value, pattern == GW_PAT_ON);
		schedule_work(&gs->led_work);
	}
}

static void gw_push_event(struct gw_status *gs, u32 type)
{
	struct gw_status_event ev = {
		.timestamp_ns = ktime_get_ns(),
		.type = type,
	};
	unsigned long flags;

	spin_lock_irqsave(&gs->fifo_lock, flags);
	ev.seq = ++gs->seq;
	if (kfifo_is_full(&gs->fifo)) {
		kfifo_skip(&gs->fifo);   /* KUI-ST-09: drop the oldest */
		gs->dropped++;
	}
	kfifo_put(&gs->fifo, ev);
	gs->last_event = type;
	spin_unlock_irqrestore(&gs->fifo_lock, flags);
	wake_up_interruptible(&gs->wq);
}

static void gw_debounce_work(struct work_struct *work)
{
	struct gw_status *gs = container_of(to_delayed_work(work), struct gw_status,
					    debounce);
	int down = gpiod_get_value_cansleep(gs->btn);
	char env[] = "GW_BUTTON=long";
	char *envp[2];
	s64 held_ms;

	if (READ_ONCE(gs->gone) || down < 0 || !!down == gs->pressed)
		return;   /* removed, or the bounce settled back where it was */
	gs->pressed = down;
	if (down) {
		gs->pressed_at = ktime_get();
		return;
	}
	held_ms = ktime_ms_delta(ktime_get(), gs->pressed_at);
	mutex_lock(&gs->cfg_lock);
	gs->press_count++;
	mutex_unlock(&gs->cfg_lock);
	if (held_ms < GW_SHORT_MAX_MS) {
		gw_push_event(gs, GW_EVENT_SHORT);
	} else if (held_ms >= GW_LONG_MIN_MS) {
		gw_push_event(gs, GW_EVENT_LONG);
		/* KUI-ST-08: a short KEY=value, not a payload */
		envp[0] = env;
		envp[1] = NULL;
		kobject_uevent_env(&gs->misc.this_device->kobj, KOBJ_CHANGE, envp);
	} else {
		return;   /* 1 to 3 s: deliberately neither */
	}
	sysfs_notify(&gs->misc.this_device->kobj, NULL, "last_event");
}

static irqreturn_t gw_btn_irq(int irq, void *data)
{
	struct gw_status *gs = data;

	/*
	 * system_wq is deprecated from Linux 7.3 (it warns on first use). The
	 * debounce has no CPU affinity, so it goes to the unbound queue.
	 */
	mod_delayed_work(system_dfl_wq, &gs->debounce, msecs_to_jiffies(gs->debounce_ms));
	return IRQ_HANDLED;
}

/* ---- file operations ---------------------------------------------------- */

/*
 * Lifetime: a process can keep /dev/gw-status open after the device is
 * unbound, so the state is reference counted instead of devm-allocated.
 * After removal every operation sees @gone and returns -ENODEV; the GPIOs
 * (devm) are never touched again because gw_stop() has cancelled the
 * timer and works and pattern changes check @gone under cfg_lock.
 */
static void gw_free(struct kref *ref)
{
	kfree(container_of(ref, struct gw_status, ref));
}

static struct gw_status *gw_from_file(struct file *f)
{
	return container_of(f->private_data, struct gw_status, misc);
}

static int gw_open(struct inode *inode, struct file *f)
{
	kref_get(&gw_from_file(f)->ref);
	return 0;
}

static int gw_release(struct inode *inode, struct file *f)
{
	kref_put(&gw_from_file(f)->ref, gw_free);
	return 0;
}

static ssize_t gw_read(struct file *f, char __user *buf, size_t count, loff_t *ppos)
{
	struct gw_status *gs = gw_from_file(f);
	struct gw_status_event ev;
	size_t done = 0;
	int ret;

	if (count < sizeof(ev))
		return -EINVAL;   /* whole records only (KUI-ST-04) */
	if (kfifo_is_empty(&gs->fifo)) {
		if (f->f_flags & O_NONBLOCK)
			return -EAGAIN;
		ret = wait_event_interruptible(gs->wq,
					       !kfifo_is_empty(&gs->fifo) || READ_ONCE(gs->gone));
		if (ret)
			return ret;   /* -ERESTARTSYS */
	}
	if (READ_ONCE(gs->gone))
		return -ENODEV;
	while (done + sizeof(ev) <= count) {
		unsigned long flags;
		bool got;

		spin_lock_irqsave(&gs->fifo_lock, flags);
		got = kfifo_get(&gs->fifo, &ev);
		spin_unlock_irqrestore(&gs->fifo_lock, flags);
		if (!got)
			break;
		if (copy_to_user(buf + done, &ev, sizeof(ev)))
			return done ? done : -EFAULT;
		done += sizeof(ev);
	}
	return done;
}

static __poll_t gw_poll(struct file *f, poll_table *wait)
{
	struct gw_status *gs = gw_from_file(f);
	__poll_t mask = 0;

	poll_wait(f, &gs->wq, wait);
	if (!kfifo_is_empty(&gs->fifo))
		mask |= EPOLLIN | EPOLLRDNORM;   /* KUI-ST-05 */
	if (READ_ONCE(gs->gone))
		mask |= EPOLLHUP;
	return mask;
}

static long gw_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct gw_status *gs = gw_from_file(f);
	void __user *uarg = (void __user *)arg;
	struct gw_status_state st;
	unsigned long flags;
	u32 v;

	switch (cmd) {
	case GW_STATUS_SET_PATTERN:
		if (get_user(v, (u32 __user *)uarg))
			return -EFAULT;
		if (v >= GW_PAT_COUNT)
			return -EINVAL;
		mutex_lock(&gs->cfg_lock);
		if (gs->gone) {
			mutex_unlock(&gs->cfg_lock);
			return -ENODEV;
		}
		gw_set_pattern(gs, v);
		mutex_unlock(&gs->cfg_lock);
		return 0;
	case GW_STATUS_GET_STATE:
		memset(&st, 0, sizeof(st));
		mutex_lock(&gs->cfg_lock);
		st.pattern = gs->pattern;
		st.button_down = gs->pressed;
		st.press_count = gs->press_count;
		mutex_unlock(&gs->cfg_lock);
		spin_lock_irqsave(&gs->fifo_lock, flags);
		st.dropped = gs->dropped;
		spin_unlock_irqrestore(&gs->fifo_lock, flags);
		return copy_to_user(uarg, &st, sizeof(st)) ? -EFAULT : 0;
	case GW_STATUS_CLEAR_STATS:
		mutex_lock(&gs->cfg_lock);
		gs->press_count = 0;
		mutex_unlock(&gs->cfg_lock);
		spin_lock_irqsave(&gs->fifo_lock, flags);
		gs->dropped = 0;
		spin_unlock_irqrestore(&gs->fifo_lock, flags);
		return 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations gw_fops = {
	.owner = THIS_MODULE,
	.open = gw_open,
	.release = gw_release,
	.read = gw_read,
	.poll = gw_poll,
	.unlocked_ioctl = gw_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
	.llseek = noop_llseek,
};

/* ---- sysfs (KUI-ST-07) -------------------------------------------------- */

static struct gw_status *gw_from_dev(struct device *dev)
{
	struct miscdevice *m = dev_get_drvdata(dev);

	return container_of(m, struct gw_status, misc);
}

static ssize_t pattern_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", gw_pattern_names[READ_ONCE(gw_from_dev(dev)->pattern)]);
}

static ssize_t pattern_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct gw_status *gs = gw_from_dev(dev);
	int i = sysfs_match_string(gw_pattern_names, buf);

	if (i < 0)
		return i;
	mutex_lock(&gs->cfg_lock);
	if (!gs->gone)
		gw_set_pattern(gs, i);
	mutex_unlock(&gs->cfg_lock);
	return count;
}
static DEVICE_ATTR_RW(pattern);

static ssize_t press_count_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct gw_status *gs = gw_from_dev(dev);
	u32 n;

	mutex_lock(&gs->cfg_lock);
	n = gs->press_count;
	mutex_unlock(&gs->cfg_lock);
	return sysfs_emit(buf, "%u\n", n);
}
static DEVICE_ATTR_RO(press_count);

static ssize_t last_event_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	static const char *const names[] = { "none", "short", "long" };
	u32 e = READ_ONCE(gw_from_dev(dev)->last_event);

	return sysfs_emit(buf, "%s\n", e < ARRAY_SIZE(names) ? names[e] : "none");
}
static DEVICE_ATTR_RO(last_event);

static struct attribute *gw_attrs[] = {
	&dev_attr_pattern.attr,
	&dev_attr_press_count.attr,
	&dev_attr_last_event.attr,
	NULL
};
ATTRIBUTE_GROUPS(gw);

/* ---- probe and removal -------------------------------------------------- */

static void gw_put(void *data)
{
	struct gw_status *gs = data;

	kref_put(&gs->ref, gw_free);
}

static void gw_stop(void *data)
{
	struct gw_status *gs = data;

	/* Runs before the GPIOs and the IRQ are released (devm order). */
	mutex_lock(&gs->cfg_lock);
	WRITE_ONCE(gs->gone, true);
	mutex_unlock(&gs->cfg_lock);
	wake_up_interruptible_all(&gs->wq);
	hrtimer_cancel(&gs->led_timer);
	cancel_work_sync(&gs->led_work);
	cancel_delayed_work_sync(&gs->debounce);
}

static int gw_status_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct gw_status *gs;
	u32 debounce_ms = GW_DEBOUNCE_MS_DEFAULT;
	int ret;

	gs = kzalloc_obj(*gs, GFP_KERNEL);
	if (!gs)
		return -ENOMEM;
	kref_init(&gs->ref);
	/* the bound device's reference, dropped last at unbind */
	ret = devm_add_action_or_reset(dev, gw_put, gs);
	if (ret)
		return ret;
	gs->dev = dev;
	INIT_KFIFO(gs->fifo);
	spin_lock_init(&gs->fifo_lock);
	init_waitqueue_head(&gs->wq);
	mutex_init(&gs->cfg_lock);   /* lives as long as gs, not the device */
	INIT_WORK(&gs->led_work, gw_led_work);
	INIT_DELAYED_WORK(&gs->debounce, gw_debounce_work);
	hrtimer_setup(&gs->led_timer, gw_led_tick, CLOCK_MONOTONIC, HRTIMER_MODE_REL);

	gs->led = devm_gpiod_get(dev, "led", GPIOD_OUT_LOW);
	if (IS_ERR(gs->led))
		return dev_err_probe(dev, PTR_ERR(gs->led), "led-gpios\n");
	gs->btn = devm_gpiod_get(dev, "button", GPIOD_IN);
	if (IS_ERR(gs->btn))
		return dev_err_probe(dev, PTR_ERR(gs->btn), "button-gpios\n");
	device_property_read_u32(dev, "debounce-interval-ms", &debounce_ms);
	/* hardware debounce when the controller has it (KUI-ST-03) */
	if (gpiod_set_debounce(gs->btn, debounce_ms * 1000) == 0)
		gs->debounce_ms = 1;
	else
		gs->debounce_ms = debounce_ms;

	/* stop timers and works before the GPIOs and IRQ go away */
	ret = devm_add_action_or_reset(dev, gw_stop, gs);
	if (ret)
		return ret;

	gs->btn_irq = gpiod_to_irq(gs->btn);
	if (gs->btn_irq < 0)
		return dev_err_probe(dev, gs->btn_irq, "button has no interrupt\n");
	ret = devm_request_threaded_irq(dev, gs->btn_irq, gw_btn_irq, NULL,
					IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING,
					dev_name(dev), gs);
	if (ret)
		return dev_err_probe(dev, ret, "button irq\n");

	gs->misc.minor = MISC_DYNAMIC_MINOR;
	gs->misc.name = "gw-status";
	gs->misc.fops = &gw_fops;
	gs->misc.parent = dev;
	gs->misc.groups = gw_groups;
	gs->misc.mode = 0660;
	platform_set_drvdata(pdev, gs);
	/* last, so nothing can open the device before it is complete */
	ret = misc_register(&gs->misc);
	if (ret)
		return dev_err_probe(dev, ret, "misc_register\n");
	dev_info(dev, "LED and button ready (debounce %s %u ms)\n",
		 gs->debounce_ms == 1 ? "hardware" : "software", debounce_ms);
	return 0;
}

static void gw_status_remove(struct platform_device *pdev)
{
	struct gw_status *gs = platform_get_drvdata(pdev);

	/*
	 * Quiesce before the misc device goes: a debounce work still queued
	 * would otherwise send a uevent on a destroyed device. Open files keep
	 * gs itself alive through their reference.
	 */
	gw_stop(gs);
	disable_irq(gs->btn_irq);
	cancel_delayed_work_sync(&gs->debounce);
	misc_deregister(&gs->misc);
}

static const struct of_device_id gw_status_of_match[] = {
	{ .compatible = "portfolio,gw-status" },
	{ }
};
MODULE_DEVICE_TABLE(of, gw_status_of_match);

static struct platform_driver gw_status_driver = {
	.driver = {
		.name = "gw-status",
		.of_match_table = gw_status_of_match,
	},
	.probe = gw_status_probe,
	.remove = gw_status_remove,
};
module_platform_driver(gw_status_driver);

MODULE_DESCRIPTION("Gateway status LED and button (teaching driver)");
MODULE_LICENSE("GPL");

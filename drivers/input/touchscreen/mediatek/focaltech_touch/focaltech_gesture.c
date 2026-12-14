/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2019 MediaTek Inc.
*/

/*****************************************************************************
 *
 * File Name: focaltech_gestrue.c
 *
 * Author: Focaltech Driver Team
 *
 * Created: 2016-08-08
 *
 * Abstract:
 *
 * Reference:
 *
 *****************************************************************************/

/*****************************************************************************
 * 1.Included header files
 *****************************************************************************/
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include "focaltech_core.h"

/******************************************************************************
 * Private constant and macro definitions using #define
 *****************************************************************************/
#define KEY_GESTURE_F13 KEY_F13
#define KEY_GESTURE_U KEY_U
#define KEY_GESTURE_UP KEY_UP
#define KEY_GESTURE_DOWN KEY_DOWN
#define KEY_GESTURE_LEFT KEY_LEFT
#define KEY_GESTURE_RIGHT KEY_RIGHT
#define KEY_GESTURE_O KEY_O
#define KEY_GESTURE_E KEY_E
#define KEY_GESTURE_M KEY_M
#define KEY_GESTURE_L KEY_L
#define KEY_GESTURE_W KEY_W
#define KEY_GESTURE_S KEY_S
#define KEY_GESTURE_V KEY_V
#define KEY_GESTURE_C KEY_C
#define KEY_GESTURE_Z KEY_Z

#define GESTURE_LEFT 0x20
#define GESTURE_RIGHT 0x21
#define GESTURE_UP 0x22
#define GESTURE_DOWN 0x23
#define GESTURE_DOUBLECLICK 0x24
#define GESTURE_O 0x30
#define GESTURE_W 0x31
#define GESTURE_M 0x32
#define GESTURE_E 0x33
#define GESTURE_L 0x44
#define GESTURE_S 0x46
#define GESTURE_V 0x54
#define GESTURE_Z 0x41
#define GESTURE_C 0x34

/*****************************************************************************
 * Private enumerations, structures and unions using typedef
 *****************************************************************************/
/*
 * gesture_id    - mean which gesture is recognised
 * point_num     - points number of this gesture
 * coordinate_x  - All gesture point x coordinate
 * coordinate_y  - All gesture point y coordinate
 * mode          - gesture enable/disable, need enable by host
 *               - 1:enable gesture function(default)  0:disable
 * active        - gesture work flag,
 *                 always set 1 when suspend, set 0 when resume
 */
struct fts_gesture_st {
	u8 gesture_id;
	u8 point_num;
	u16 coordinate_x[FTS_GESTURE_POINTS_MAX];
	u16 coordinate_y[FTS_GESTURE_POINTS_MAX];
	u8 active;
};

/*****************************************************************************
 * Static variables
 *****************************************************************************/
struct tran_gesture_data_buf {
	u8 header[10];
	u8 data[4];
	u8 extra[335];
};

enum tran_gesture_type {
	TRAN_GESTURE_CHAR_ALL = 0,
	TRAN_GESTURE_DOUBLE,
	TRAN_GESTURE_MUSIC,
	TRAN_GESTURE_CHAR,
};

struct tran_gesture_map {
	char name[2];
	u8 enabled;
	u8 code;
	enum tran_gesture_type type;
};

static DEFINE_MUTEX(gesture_data_mutex);
static struct tran_gesture_data_buf gesture_data;
static int gesturedouble_enabled;
static int gesturemusic_enabled;
static int gesturechar_enabled;

static struct tran_gesture_map gesture_maps[] = {
	{ { 'a', 'l' }, 0, 0xff, TRAN_GESTURE_CHAR_ALL },
	{ { 'c', 'c' }, 0, 0xcc, TRAN_GESTURE_DOUBLE },
	{ { 'a', 'a' }, 0, 0xaa, TRAN_GESTURE_MUSIC },
	{ { 'b', 'b' }, 0, 0xbb, TRAN_GESTURE_MUSIC },
	{ { 'a', 'b' }, 0, 0xab, TRAN_GESTURE_MUSIC },
	{ { 'b', 'a' }, 0, 0xba, TRAN_GESTURE_MUSIC },
	{ { 'w', '0' }, 0, 'w',  TRAN_GESTURE_CHAR },
	{ { 'o', '0' }, 0, 'o',  TRAN_GESTURE_CHAR },
	{ { 'm', '0' }, 0, 'm',  TRAN_GESTURE_CHAR },
	{ { 'e', '0' }, 0, 'e',  TRAN_GESTURE_CHAR },
	{ { 'c', '0' }, 0, 'c',  TRAN_GESTURE_CHAR },
	{ { 'z', '0' }, 0, 'z',  TRAN_GESTURE_CHAR },
	{ { 's', '0' }, 0, 's',  TRAN_GESTURE_CHAR },
	{ { 'v', '0' }, 0, 'v',  TRAN_GESTURE_CHAR },
	{ { 'l', '0' }, 0, 'l',  TRAN_GESTURE_CHAR },
};

static struct fts_gesture_st fts_gesture_data;
static struct input_dev *gesture_input_dev;

static void fts_sync_gesture_mode(struct fts_ts_data *ts_data)
{
	if (gesturedouble_enabled || gesturechar_enabled || gesturemusic_enabled)
		ts_data->gesture_mode = ENABLE;
	else
		ts_data->gesture_mode = DISABLE;
}

/*****************************************************************************
 * Global variable or extern global variabls/functions
 *****************************************************************************/

/*****************************************************************************
 * Static function prototypes
 *****************************************************************************/
static ssize_t fts_gesture_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	int count = 0;
	u8 val = 0;
	struct fts_ts_data *ts_data = fts_data;

	mutex_lock(&ts_data->input_dev->mutex);
	fts_read_reg(FTS_REG_GESTURE_EN, &val);
	count = scnprintf(buf, PAGE_SIZE, "Gesture Mode:%s\n",
			  ts_data->gesture_mode ? "On" : "Off");
	count += scnprintf(buf + count, PAGE_SIZE - count, "Reg(0xD0)=%d\n",
			   val);
	mutex_unlock(&ts_data->input_dev->mutex);

	return count;
}

static ssize_t fts_gesture_store(struct device *dev,
				 struct device_attribute *attr, const char *buf,
				 size_t count)
{
	struct fts_ts_data *ts_data = fts_data;

	mutex_lock(&ts_data->input_dev->mutex);
	mutex_lock(&gesture_data_mutex);
	if (FTS_SYSFS_ECHO_ON(buf)) {
		FTS_DEBUG("enable gesture");
		gesturedouble_enabled = 1;
		gesture_maps[1].enabled = 1;
	} else if (FTS_SYSFS_ECHO_OFF(buf)) {
		FTS_DEBUG("disable gesture");
		gesturedouble_enabled = 0;
		gesture_maps[1].enabled = 0;
	}
	fts_sync_gesture_mode(ts_data);
	mutex_unlock(&gesture_data_mutex);
	mutex_unlock(&ts_data->input_dev->mutex);

	return count;
}

static ssize_t fts_gesture_buf_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	int count = 0;
	int i = 0;
	struct input_dev *input_dev = fts_data->input_dev;
	struct fts_gesture_st *gesture = &fts_gesture_data;

	mutex_lock(&input_dev->mutex);
	count = scnprintf(buf, PAGE_SIZE, "Gesture ID:%d\n",
			  gesture->gesture_id);
	count += scnprintf(buf + count, PAGE_SIZE - count,
			   "Gesture PointNum:%d\n", gesture->point_num);
	count += scnprintf(buf + count, PAGE_SIZE - count,
			   "Gesture Points Buffer:\n");

	/* save point data,max:6 */
	for (i = 0; i < FTS_GESTURE_POINTS_MAX; i++) {
		count += scnprintf(buf + count, PAGE_SIZE - count,
				   "%3d(%4d,%4d) ", i,
				   gesture->coordinate_x[i],
				   gesture->coordinate_y[i]);
		if ((i + 1) % 4 == 0)
			count += scnprintf(buf + count, PAGE_SIZE - count,
					   "\n");
	}
	count += scnprintf(buf + count, PAGE_SIZE - count, "\n");
	mutex_unlock(&input_dev->mutex);

	return count;
}

static ssize_t fts_gesture_buf_store(struct device *dev,
				     struct device_attribute *attr,
				     const char *buf, size_t count)
{
	return -EPERM;
}

/* sysfs gesture node
 *   read example: cat  fts_gesture_mode       ---read gesture mode
 *   write example:echo 1 > fts_gesture_mode   --- write gesture mode to 1
 *
 */
static DEVICE_ATTR(fts_gesture_mode, 0644, fts_gesture_show, fts_gesture_store);
/*
 *   read example: cat fts_gesture_buf        --- read gesture buf
 */
static DEVICE_ATTR(fts_gesture_buf, 0644, fts_gesture_buf_show,
		   fts_gesture_buf_store);

static struct attribute *fts_gesture_mode_attrs[] = {
	&dev_attr_fts_gesture_mode.attr, &dev_attr_fts_gesture_buf.attr, NULL,
};

static struct attribute_group fts_gesture_group = {
	.attrs = fts_gesture_mode_attrs,
};

static int fts_create_gesture_sysfs(struct device *dev)
{
	int ret = 0;

	ret = sysfs_create_group(&dev->kobj, &fts_gesture_group);
	if (ret) {
		FTS_ERROR("gesture sys node create fail");
		sysfs_remove_group(&dev->kobj, &fts_gesture_group);
		return ret;
	}

	return 0;
}

static ssize_t gesture_status_read(struct file *file, char __user *buf,
				   size_t count, loff_t *ppos)
{
	char *kbuf;
	char *p;
	int i;
	ssize_t len;

	if (*ppos > 0)
		return 0;

	kbuf = kmalloc(PAGE_SIZE, GFP_KERNEL);
	if (!kbuf)
		return -ENOMEM;

	p = kbuf;
	mutex_lock(&gesture_data_mutex);
	for (i = 0; i < ARRAY_SIZE(gesture_maps); i++) {
		p += scnprintf(p, PAGE_SIZE - (p - kbuf), "%c%c : %d\n",
			       gesture_maps[i].name[0],
			       gesture_maps[i].name[1],
			       gesture_maps[i].enabled);
	}
	mutex_unlock(&gesture_data_mutex);

	len = p - kbuf;
	if (len > count)
		len = count;
	if (copy_to_user(buf, kbuf, len)) {
		kfree(kbuf);
		return -EFAULT;
	}
	*ppos += len;
	kfree(kbuf);

	return len;
}

static ssize_t gesture_status_write(struct file *file, const char __user *buf,
				    size_t count, loff_t *ppos)
{
	return count;
}

static const struct file_operations gesture_fops2 = {
	.owner = THIS_MODULE,
	.read = gesture_status_read,
	.write = gesture_status_write,
};

static ssize_t gesture_data_read(struct file *file, char __user *buf,
				 size_t count, loff_t *ppos)
{
	char kbuf[8];
	u8 ges;
	char ch;
	ssize_t len;

	if (*ppos > 0)
		return 0;

	mutex_lock(&gesture_data_mutex);
	ges = gesture_data.data[0];
	mutex_unlock(&gesture_data_mutex);

	ch = (ges == 0xcc) ? 'f' : (char)ges;
	len = scnprintf(kbuf, sizeof(kbuf), "%c\n", ch);
	if (len > count)
		len = count;
	if (copy_to_user(buf, kbuf, len))
		return -EFAULT;

	*ppos += len;
	FTS_INFO("[GESTURE]CTP gesture ges:0x%02x char:%c", ges, ch);

	return len;
}

static ssize_t gesture_data_write(struct file *file, const char __user *buf,
				  size_t count, loff_t *ppos)
{
	char cmd[4] = { 0 };
	int enable;
	struct tran_gesture_map *matched = NULL;
	int i;

	if (count < 3)
		return -EINVAL;

	if (copy_from_user(cmd, buf, 3)) {
		FTS_ERROR("[GESTURE]copy_from_user failed");
		return -EFAULT;
	}

	if (cmd[2] == '1')
		enable = 1;
	else if (cmd[2] == '2')
		enable = 0;
	else
		return -EINVAL;

	mutex_lock(&gesture_data_mutex);
	for (i = 0; i < ARRAY_SIZE(gesture_maps); i++) {
		if (strncmp(cmd, gesture_maps[i].name, 2) == 0) {
			matched = &gesture_maps[i];
			break;
		}
	}

	if (!matched || matched->code == 0) {
		mutex_unlock(&gesture_data_mutex);
		FTS_ERROR("[GESTURE]bad cmd: %c%c%c", cmd[0], cmd[1], cmd[2]);
		return -EINVAL;
	}

	FTS_INFO("[GESTURE]gesture_data_write code[0x%02x] enable[%d]",
		 matched->code, enable);

	matched->enabled = enable ? 1 : 0;

	switch (matched->type) {
	case TRAN_GESTURE_DOUBLE:
		gesturedouble_enabled = enable;
		break;
	case TRAN_GESTURE_MUSIC:
		gesturemusic_enabled = 0;
		for (i = 0; i < ARRAY_SIZE(gesture_maps); i++) {
			if (gesture_maps[i].type == TRAN_GESTURE_MUSIC &&
			    gesture_maps[i].enabled) {
				gesturemusic_enabled = 1;
				break;
			}
		}
		break;
	case TRAN_GESTURE_CHAR_ALL:
		gesturechar_enabled = enable;
		break;
	default:
		break;
	}

	if (fts_data)
		fts_sync_gesture_mode(fts_data);
	mutex_unlock(&gesture_data_mutex);

	return count;
}

static const struct file_operations gesture_fops1 = {
	.owner = THIS_MODULE,
	.read = gesture_data_read,
	.write = gesture_data_write,
};

static int gesture_init_node(void)
{
	struct proc_dir_entry *entry;

	memset(&gesture_data, 0, sizeof(gesture_data));
	entry = proc_create("gesture_function", 0666, NULL, &gesture_fops1);
	if (!entry) {
		FTS_ERROR("[GESTURE]Couldn't create proc entry[gesture_function]!");
		return -ENOMEM;
	}

	entry = proc_create("gesture_state", 0666, NULL, &gesture_fops2);
	if (!entry) {
		FTS_ERROR("[GESTURE]Couldn't create proc entry[gesture_state]!");
		remove_proc_entry("gesture_function", NULL);
		return -ENOMEM;
	}

	FTS_INFO("[GESTURE]Create proc entry[gesture_function/gesture_state] success!");
	return 0;
}

static void gesture_deinit_node(void)
{
	remove_proc_entry("gesture_state", NULL);
	remove_proc_entry("gesture_function", NULL);
}

static u8 fts_gesture_id_to_tran(int gesture_id)
{
	switch (gesture_id) {
	case GESTURE_DOUBLECLICK:
		return 0xcc;
	case GESTURE_LEFT:
		return 0xbb;
	case GESTURE_RIGHT:
		return 0xaa;
	case GESTURE_UP:
		return 0xba;
	case GESTURE_DOWN:
		return 0xab;
	case GESTURE_O:
		return 'o';
	case GESTURE_W:
		return 'w';
	case GESTURE_M:
		return 'm';
	case GESTURE_E:
		return 'e';
	case GESTURE_C:
		return 'c';
	case GESTURE_S:
		return 's';
	case GESTURE_V:
		return 'v';
	case GESTURE_Z:
		return 'z';
	case GESTURE_L:
		return 'l';
	default:
		return 0xff;
	}
}

static void fts_gesture_report(struct input_dev *input_dev, int gesture_id)
{
	u8 code;
	int i;

	FTS_DEBUG("gesture_id:0x%x", gesture_id);
	code = fts_gesture_id_to_tran(gesture_id);
	if (code == 0xff)
		return;

	mutex_lock(&gesture_data_mutex);
	for (i = 0; i < ARRAY_SIZE(gesture_maps); i++) {
		if (gesture_maps[i].code == code) {
			if (gesture_maps[i].type == TRAN_GESTURE_CHAR &&
			    gesturechar_enabled != 1)
				break;
			if (!gesture_maps[i].enabled)
				break;

			gesture_data.data[0] = code;
			gesture_data.data[1] = 0;
			gesture_data.data[2] = 0;
			gesture_data.data[3] = 0;
			mutex_unlock(&gesture_data_mutex);

			if (fts_data && fts_data->dev)
				pm_wakeup_event(fts_data->dev, 1000);

			input_report_key(gesture_input_dev ? gesture_input_dev : input_dev,
					 KEY_GESTURE_F13, 1);
			input_sync(gesture_input_dev ? gesture_input_dev : input_dev);
			input_report_key(gesture_input_dev ? gesture_input_dev : input_dev,
					 KEY_GESTURE_F13, 0);
			input_sync(gesture_input_dev ? gesture_input_dev : input_dev);

			if (code == 0xcc && gesture_input_dev) {
				input_report_key(gesture_input_dev, KEY_WAKEUP, 1);
				input_sync(gesture_input_dev);
				input_report_key(gesture_input_dev, KEY_WAKEUP, 0);
				input_sync(gesture_input_dev);
			}

			FTS_INFO("[GESTURE]gesture report KEY_F13 (0x%02x) done!",
				 code);
			return;
		}
	}
	mutex_unlock(&gesture_data_mutex);

	FTS_INFO("[GESTURE]gesture 0x%02x (raw 0x%x) disabled", code, gesture_id);
}

/*****************************************************************************
 * Name: fts_gesture_readdata
 * Brief: Read information about gesture: enable flag/gesture points..., if ges-
 *        true enable, save gesture points' information, and report to OS.
 *        It will be called this function every interrupt
 *		  when FTS_GESTURE_EN = 1
 *        gesture data length: 1(enable) + 1(reserve) + 2(header) + 6 * 4
 * Input: ts_data - global struct data
 *        data    - gesture data buffer if non-flash, else NULL
 * Output:
 * Return: 0 - read gesture data successfully, the report data is gesture data
 *         1 - tp not in suspend/gesture not enable in TP FW
 *         -Exx - error
 *****************************************************************************/
int fts_gesture_readdata(struct fts_ts_data *ts_data, u8 *data)
{
	int ret = 0;
	int i = 0;
	int index = 0;
	u8 buf[FTS_GESTURE_DATA_LEN] = {0};
	struct input_dev *input_dev = ts_data->input_dev;
	struct fts_gesture_st *gesture = &fts_gesture_data;

	if (!ts_data->suspended || !gesture->active)
		return 1;


	ret = fts_read_reg(FTS_REG_GESTURE_EN, &buf[0]);
	if ((ret < 0) || (buf[0] != ENABLE)) {
		FTS_DEBUG("gesture not enable in fw, don't process gesture");
		return 1;
	}

	buf[2] = FTS_REG_GESTURE_OUTPUT_ADDRESS;
	ret = fts_read(&buf[2], 1, &buf[2], FTS_GESTURE_DATA_LEN - 2);
	if (ret < 0) {
		FTS_ERROR("read gesture header data fail");
		return ret;
	}

	/* init variable before read gesture point */
	memset(gesture->coordinate_x, 0, FTS_GESTURE_POINTS_MAX * sizeof(u16));
	memset(gesture->coordinate_y, 0, FTS_GESTURE_POINTS_MAX * sizeof(u16));
	gesture->gesture_id = buf[2];
	gesture->point_num = buf[3];
	FTS_DEBUG("gesture_id=%d, point_num=%d", gesture->gesture_id,
		  gesture->point_num);

	/* save point data,max:6 */
	for (i = 0; i < FTS_GESTURE_POINTS_MAX; i++) {
		index = 4 * i + 4;
		gesture->coordinate_x[i] =
			(u16)(((buf[0 + index] & 0x0F) << 8) + buf[1 + index]);
		gesture->coordinate_y[i] =
			(u16)(((buf[2 + index] & 0x0F) << 8) + buf[3 + index]);
	}

	/* report gesture to OS */
	fts_gesture_report(input_dev, gesture->gesture_id);
	return 0;
}

void fts_gesture_recovery(struct fts_ts_data *ts_data)
{
	if (fts_gesture_data.active && ts_data->suspended) {
		FTS_DEBUG("gesture recovery...");
		fts_write_reg(0xD1, 0xFF);
		fts_write_reg(0xD2, 0xFF);
		fts_write_reg(0xD5, 0xFF);
		fts_write_reg(0xD6, 0xFF);
		fts_write_reg(0xD7, 0xFF);
		fts_write_reg(0xD8, 0xFF);
		fts_write_reg(FTS_REG_GESTURE_EN, ENABLE);
	}
}

int fts_gesture_suspend(struct fts_ts_data *ts_data)
{
	int i = 0;
	u8 state = 0xFF;

	FTS_FUNC_ENTER();
	if (enable_irq_wake(ts_data->irq))
		FTS_DEBUG("enable_irq_wake(irq:%d) fail", ts_data->irq);


	for (i = 0; i < 5; i++) {
		fts_write_reg(0xD1, 0xFF);
		fts_write_reg(0xD2, 0xFF);
		fts_write_reg(0xD5, 0xFF);
		fts_write_reg(0xD6, 0xFF);
		fts_write_reg(0xD7, 0xFF);
		fts_write_reg(0xD8, 0xFF);
		fts_write_reg(FTS_REG_GESTURE_EN, ENABLE);
		msleep(20);
		fts_read_reg(FTS_REG_GESTURE_EN, &state);
		if (state == ENABLE)
			break;
	}

	if (i >= 5) {
		FTS_ERROR("make IC enter into gesture(suspend) fail,state:%x",
			  state);
		if (disable_irq_wake(ts_data->irq))
			FTS_DEBUG("disable_irq_wake(irq:%d) fail", ts_data->irq);
		fts_gesture_data.active = DISABLE;
		return -EIO;
	}

	fts_gesture_data.active = ENABLE;
	FTS_INFO("Enter into gesture(suspend) successfully");

	FTS_FUNC_EXIT();
	return 0;
}

int fts_gesture_resume(struct fts_ts_data *ts_data)
{
	int i = 0;
	u8 state = 0xFF;

	FTS_FUNC_ENTER();
	if (!fts_gesture_data.active) {
		FTS_DEBUG("gesture active is disable, return immediately");
		return -EINVAL;
	}

	fts_gesture_data.active = DISABLE;
	mutex_lock(&gesture_data_mutex);
	gesture_data.data[0] = 0;
	mutex_unlock(&gesture_data_mutex);

	if (disable_irq_wake(ts_data->irq))
		FTS_DEBUG("disable_irq_wake(irq:%d) fail", ts_data->irq);


	for (i = 0; i < 5; i++) {
		fts_write_reg(FTS_REG_GESTURE_EN, DISABLE);
		msleep(20);
		fts_read_reg(FTS_REG_GESTURE_EN, &state);
		if (state == DISABLE)
			break;
	}

	if (i >= 5)
		FTS_ERROR("make IC exit gesture(resume) fail,state:%x", state);
	else
		FTS_INFO("resume from gesture successfully");

	FTS_FUNC_EXIT();
	return 0;
}

int fts_gesture_init(struct fts_ts_data *ts_data)
{
	struct input_dev *input_dev = ts_data->input_dev;

	FTS_FUNC_ENTER();
	input_set_capability(input_dev, EV_KEY, KEY_POWER);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_F13);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_U);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_UP);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_DOWN);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_LEFT);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_RIGHT);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_O);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_E);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_M);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_L);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_W);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_S);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_V);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_Z);
	input_set_capability(input_dev, EV_KEY, KEY_GESTURE_C);

	__set_bit(KEY_GESTURE_F13, input_dev->keybit);
	__set_bit(KEY_GESTURE_RIGHT, input_dev->keybit);
	__set_bit(KEY_GESTURE_LEFT, input_dev->keybit);
	__set_bit(KEY_GESTURE_UP, input_dev->keybit);
	__set_bit(KEY_GESTURE_DOWN, input_dev->keybit);
	__set_bit(KEY_GESTURE_U, input_dev->keybit);
	__set_bit(KEY_GESTURE_O, input_dev->keybit);
	__set_bit(KEY_GESTURE_E, input_dev->keybit);
	__set_bit(KEY_GESTURE_M, input_dev->keybit);
	__set_bit(KEY_GESTURE_W, input_dev->keybit);
	__set_bit(KEY_GESTURE_L, input_dev->keybit);
	__set_bit(KEY_GESTURE_S, input_dev->keybit);
	__set_bit(KEY_GESTURE_V, input_dev->keybit);
	__set_bit(KEY_GESTURE_C, input_dev->keybit);
	__set_bit(KEY_GESTURE_Z, input_dev->keybit);

	fts_create_gesture_sysfs(ts_data->dev);
	if (gesture_init_node())
		FTS_ERROR("gesture_init_node fail");

	device_init_wakeup(ts_data->dev, true);

	gesture_input_dev = input_allocate_device();
	if (gesture_input_dev) {
		gesture_input_dev->name = "fts_gesture";
		gesture_input_dev->id.bustype = BUS_I2C;
		gesture_input_dev->dev.parent = ts_data->dev;
		input_set_capability(gesture_input_dev, EV_KEY, KEY_GESTURE_F13);
		input_set_capability(gesture_input_dev, EV_KEY, KEY_WAKEUP);
		if (input_register_device(gesture_input_dev)) {
			FTS_ERROR("Failed to register gesture_input_dev");
			input_free_device(gesture_input_dev);
			gesture_input_dev = NULL;
		}
	}

	memset(&fts_gesture_data, 0, sizeof(struct fts_gesture_st));
	ts_data->gesture_mode = FTS_GESTURE_EN;

	FTS_FUNC_EXIT();
	return 0;
}

int fts_gesture_exit(struct fts_ts_data *ts_data)
{
	FTS_FUNC_ENTER();
	if (gesture_input_dev) {
		input_unregister_device(gesture_input_dev);
		gesture_input_dev = NULL;
	}
	gesture_deinit_node();
	sysfs_remove_group(&ts_data->dev->kobj, &fts_gesture_group);
	FTS_FUNC_EXIT();
	return 0;
}

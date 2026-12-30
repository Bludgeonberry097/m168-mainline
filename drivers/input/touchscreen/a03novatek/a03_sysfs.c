// SPDX-License-Identifier: GPL-2.0
/* Minimal A03 Core Novatek sysfs surface; no factory/proc interfaces. */
#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/sysfs.h>
#include "nt36xxx.h"

char lcd_name[100];

extern ssize_t nvt_sys_suspend_store(const char *buf, size_t count);

static ssize_t ts_suspend_show(struct device *dev,
                              struct device_attribute *attr, char *buf)
{
    return sysfs_emit(buf, "%d\n", nvt_suspend_state);
}

static ssize_t ts_suspend_store(struct device *dev,
                                struct device_attribute *attr,
                                const char *buf, size_t count)
{
    return nvt_sys_suspend_store(buf, count);
}

static DEVICE_ATTR_RW(ts_suspend);

static struct attribute *a03_novatek_attrs[] = {
    &dev_attr_ts_suspend.attr,
    NULL,
};

const struct attribute_group novatek_attr_group = {
    .attrs = a03_novatek_attrs,
};

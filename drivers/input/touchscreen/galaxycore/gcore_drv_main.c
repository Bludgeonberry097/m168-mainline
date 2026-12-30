/*
 * GalaxyCore touchscreen driver
 *
 * Copyright (C) 2021 GalaxyCore Incorporated
 *
 * Copyright (C) 2021 Neo Chen <neo_chen@gcoreinc.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */

#include "gcore_drv_common.h"

#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/of_irq.h>
#include <linux/gpio.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/kthread.h>
#include <linux/slab.h>
#include <linux/sched.h>
#ifdef CONFIG_DRM
#include <drm/drm_panel.h>
struct drm_panel *gcore_active_panel;
#endif

#define GTP_TRANS_X(x, tpd_x_res, lcm_x_res)     (((x)*(lcm_x_res))/(tpd_x_res))
#define GTP_TRANS_Y(y, tpd_y_res, lcm_y_res)     (((y)*(lcm_y_res))/(tpd_y_res))

struct gcore_exp_fn_data fn_data = {
	.initialized = false,
	.fn_inited = false,
};

struct gcore_exp_fn *p_fwu_fn = &fw_update_fn;

#if 0

void gcore_new_function_register(struct gcore_exp_fn *exp_fn)
{
	GTP_DEBUG("gcore_new_function_register fn: %d", exp_fn->fn_type);

	if (!fn_data.initialized) {
		INIT_LIST_HEAD(&fn_data.list);
		fn_data.initialized = true;
	}

	list_add_tail(&exp_fn->link, &fn_data.list);

	if (fn_data.fn_inited) {
		if (exp_fn->init != NULL) {
			exp_fn->init(fn_data.gdev);
		}
	}

	return;
}

EXPORT_SYMBOL(gcore_new_function_register);

void gcore_new_function_unregister(struct gcore_exp_fn *exp_fn)
{
	struct gcore_exp_fn *fn = NULL;
	struct gcore_exp_fn *fn_temp = NULL;

	GTP_DEBUG("gcore_new_function_unregister fn: %d", exp_fn->fn_type);

	if (!list_empty(&fn_data.list)) {
		list_for_each_entry_safe(fn, fn_temp, &fn_data.list, link) {
			if ((fn == exp_fn) && (fn->remove != NULL)) {
				fn->remove(fn_data.gdev);
				list_del(&fn->link);
			}
		}
	}
}

EXPORT_SYMBOL(gcore_new_function_unregister);

#endif

void gcore_irq_enable(struct gcore_dev *gdev)
{
	unsigned long flags;

	spin_lock_irqsave(&gdev->irq_flag_lock, flags);

	if (gdev->irq_flag == 0) {
		gdev->irq_flag = 1;
		spin_unlock_irqrestore(&gdev->irq_flag_lock, flags);
		enable_irq(gdev->touch_irq);
	} else if (gdev->irq_flag == 1) {
		spin_unlock_irqrestore(&gdev->irq_flag_lock, flags);
		GTP_ERROR("Touch Eint already enabled!");
	} else {
		spin_unlock_irqrestore(&gdev->irq_flag_lock, flags);
		GTP_ERROR("Invalid irq_flag %d!", gdev->irq_flag);
	}
	/*GTP_DEBUG("Enable irq_flag=%d",g_touch.irq_flag); */

}

void gcore_irq_disable(struct gcore_dev *gdev)
{
	unsigned long flags;

	spin_lock_irqsave(&gdev->irq_flag_lock, flags);

	if (gdev->irq_flag == 0) {
		spin_unlock_irqrestore(&gdev->irq_flag_lock, flags);
		GTP_ERROR("Touch Eint already disable!");
		return;
	}

	gdev->irq_flag = 0;

	spin_unlock_irqrestore(&gdev->irq_flag_lock, flags);

	disable_irq(gdev->touch_irq);
/* disable_irq_nosync(gdev->touch_irq); */

}

#ifndef CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM
int gcore_get_gpio_info(struct gcore_dev *gdev, struct device_node *node)
{
	enum of_gpio_flags flags;
	int ret;

	gdev->irq_gpio = of_get_named_gpio_flags(node, "irq-gpio", 0, &flags);
	if (gdev->irq_gpio == -EPROBE_DEFER)
		return -EPROBE_DEFER;
	if (!gpio_is_valid(gdev->irq_gpio))
		return gdev->irq_gpio < 0 ? gdev->irq_gpio : -EINVAL;
	ret = gpio_request(gdev->irq_gpio, "gcore-irq");
	if (ret)
		return ret;
	gdev->irq_gpio_requested = true;

	gdev->rst_gpio = of_get_named_gpio_flags(node, "rst-gpio", 0, &flags);
	if (gdev->rst_gpio == -EPROBE_DEFER)
		return -EPROBE_DEFER;
	if (!gpio_is_valid(gdev->rst_gpio))
		return gdev->rst_gpio < 0 ? gdev->rst_gpio : -EINVAL;
	ret = gpio_request(gdev->rst_gpio, "gcore-reset");
	if (ret)
		return ret;
	gdev->rst_gpio_requested = true;
	return 0;
}

void gcore_free_gpio(struct gcore_dev *gdev)
{
	if (gdev->rst_gpio_requested) {
		gpio_free(gdev->rst_gpio);
		gdev->rst_gpio_requested = false;
	}
	if (gdev->irq_gpio_requested) {
		gpio_free(gdev->irq_gpio);
		gdev->irq_gpio_requested = false;
	}
}

#endif

#ifdef CONFIG_DRM
int gcore_ts_check_dt(struct device_node *np)
{
	int i;
	int count;
	struct device_node *node;
	struct drm_panel *panel;

	count = of_count_phandle_with_args(np, "panel", NULL);
	if (count <= 0)
		return 0;

	for (i = 0; i < count; i++) {
		node = of_parse_phandle(np, "panel", i);
		panel = of_drm_find_panel(node);
		of_node_put(node);
		if (!IS_ERR(panel)) {
			gcore_active_panel = panel;
			GTP_DEBUG("%s:find\n", __func__);
			return 0;
		}
	}

	GTP_ERROR("%s: not find\n", __func__);
	return -ENODEV;
}

int gcore_ts_check_default_tp(struct device_node *dt, const char *prop)
{
	const char **gcore_active_tp = NULL;
	int count = 0;
	int tmp = 0;
	int score = 0;
	const char *active;
	int ret = 0;
	int i = 0;

	count = of_property_count_strings(dt->parent, prop);
	if (count <= 0 || count > 3)
		return -ENODEV;

	gcore_active_tp = kcalloc(count, sizeof(char *), GFP_KERNEL);
	if (!gcore_active_tp) {
		GTP_ERROR("Goodix alloc failed\n");
		return -ENOMEM;
	}

	ret = of_property_read_string_array(dt->parent, prop, gcore_active_tp, count);
	if (ret < 0) {
		GTP_ERROR("fail to read %s %d\n", prop, ret);
		ret = -ENODEV;
		goto out;
	}

	for (i = 0; i < count; i++) {
		active = gcore_active_tp[i];
		if (active != NULL) {
			tmp = of_device_is_compatible(dt, active);
			if (tmp > 0)
				score++;
		}
	}

	if (score <= 0) {
		GTP_ERROR("not match this driver\n");
		ret = -ENODEV;
		goto out;
	}
	ret = 0;
out:
	kfree(gcore_active_tp);
	return ret;
}
#endif

int gcore_get_dts_info(struct gcore_dev *gdev)
{
#if defined(CONFIG_TOUCH_DRIVER_RUN_ON_SPRD_PLATFORM)
	struct device_node *node = gdev->bus_device->dev.of_node;
	if (!node || !of_device_is_compatible(node, "touchpanel"))
		return -ENODEV;
	return gcore_get_gpio_info(gdev, node);
#else
	return -EINVAL;
#endif
}

int gcore_input_device_init(struct gcore_dev *gdev)
{
	int ret;

	gdev->input_device = input_allocate_device();
	if (!gdev->input_device)
		return -ENOMEM;
	gdev->input_device->name = GTP_DRIVER_NAME;
	gdev->input_device->phys = "gcore/input0";
	gdev->input_device->id.bustype = BUS_SPI;
	gdev->input_device->dev.parent = &gdev->bus_device->dev;
	set_bit(EV_SYN, gdev->input_device->evbit);
	set_bit(EV_KEY, gdev->input_device->evbit);
	set_bit(EV_ABS, gdev->input_device->evbit);
	set_bit(BTN_TOUCH, gdev->input_device->keybit);
	set_bit(INPUT_PROP_DIRECT, gdev->input_device->propbit);
	input_set_abs_params(gdev->input_device, ABS_MT_POSITION_X, 0,
			     TOUCH_REPORT_X_MAX, 0, 0);
	input_set_abs_params(gdev->input_device, ABS_MT_POSITION_Y, 0,
			     TOUCH_REPORT_Y_MAX, 0, 0);
	ret = input_mt_init_slots(gdev->input_device, GTP_MAX_TOUCH,
				  INPUT_MT_DIRECT);
	if (ret) {
		input_free_device(gdev->input_device);
		gdev->input_device = NULL;
		return ret;
	}
	input_set_drvdata(gdev->input_device, gdev);
	ret = input_register_device(gdev->input_device);
	if (ret) {
		input_free_device(gdev->input_device);
		gdev->input_device = NULL;
		return ret;
	}
	return 0;
}

void gcore_input_device_deinit(struct gcore_dev *gdev)
{
	if (gdev->input_device) {
		input_unregister_device(gdev->input_device);
		gdev->input_device = NULL;
	}
}

void gcore_touch_down(struct input_dev *dev, s32 x, s32 y, u8 id)
{
#ifdef CONFIG_ENABLE_TYPE_B_PROCOTOL
	input_mt_slot(dev, id);
	input_mt_report_slot_state(dev, MT_TOOL_FINGER, true);
	input_report_abs(dev, ABS_MT_POSITION_X, x);
	input_report_abs(dev, ABS_MT_POSITION_Y, y);
#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM
	input_report_abs(dev, ABS_MT_PRESSURE, 100);
#endif

#else
	input_report_key(dev, BTN_TOUCH, 1);	/* for single-touch device */
	input_report_abs(dev, ABS_MT_POSITION_X, x);
	input_report_abs(dev, ABS_MT_POSITION_Y, y);
	input_mt_sync(dev);
#endif
}

void gcore_touch_up(struct input_dev *dev, u8 id)
{
#ifdef CONFIG_ENABLE_TYPE_B_PROCOTOL
	input_mt_slot(dev, id);
	input_mt_report_slot_state(dev, MT_TOOL_FINGER, false);
#else
	input_report_key(dev, BTN_TOUCH, 0);	/* for single-touch device */
	input_mt_sync(dev);
#endif
}

void gcore_touch_release_all_point(struct input_dev *dev)
{
	int i = 0;

	GTP_DEBUG("gcore touch release all point");

#ifdef CONFIG_ENABLE_TYPE_B_PROCOTOL
	for (i = 0; i < GTP_MAX_TOUCH; i++) {
		gcore_touch_up(dev, i);
	}

	input_report_key(dev, BTN_TOUCH, 0);
	input_report_key(dev, BTN_TOOL_FINGER, 0);
#else
	gcore_touch_up(dev, 0);
#endif

	input_sync(dev);
}

#ifdef CONFIG_ENABLE_GESTURE_WAKEUP
void gcore_gesture_event_handler(struct input_dev *dev, int id)
{

	if ((!id) || (id >= GESTURE_MAX)) {
		return;
	}

	GTP_DEBUG("gesture id = %d", id);

	switch (id) {
	case GESTURE_DOUBLE_CLICK:
		GTP_DEBUG("double click gesture event");
		input_report_key(dev, GESTURE_KEY, 1);
		input_sync(dev);
		input_report_key(dev, GESTURE_KEY, 0);
		input_sync(dev);
		break;

	case GESTURE_UP:
		break;

	case GESTURE_DOWN:
		break;

	case GESTURE_LEFT:
		break;

	case GESTURE_RIGHT:
		break;

	case GESTURE_C:
		GTP_DEBUG("double click gesture event");
		input_report_key(dev, KEY_F24, 1);
		input_sync(dev);
		input_report_key(dev, KEY_F24, 0);
		input_sync(dev);
		break;

	case GESTURE_E:
		break;

	case GESTURE_M:
		break;

	case GESTURE_N:
		break;

	case GESTURE_O:
		break;

	case GESTURE_S:
		break;

	case GESTURE_V:
		break;

	case GESTURE_W:
		break;

	case GESTURE_Z:
		break;

	default:
		break;
	}

}
#endif

int gc7202_tp_esd = 1;

static u8 Cal8bitsChecksum(u8 *array, u16 length)
{
	s32 s32Checksum = 0;
	u16 i;

	for (i = 0; i < length; i++) {
		s32Checksum += array[i];
	}

	return (u8) (((~s32Checksum) + 1) & 0xFF);
}

int gcore_hostdownload_esd_protect(struct gcore_dev *gdev)
{
	u8 *coor_data = &gdev->touch_data[0];
	int sum = 0;
	int count = 0;
	int i = 0;

	if (coor_data[0] == 0xB1) {
		/* santiy check coor data follow 0 */
		for (i = 1; i < 64; i++) {
			sum += coor_data[i];
		}

		if (!sum) {
			if (!gdev->tp_suspend) {
				while ((!gc7202_tp_esd) && (count < 100)) {
					usleep_range(10000, 11000);
					count++;
				}

				gc7202_tp_esd = 0;

				GTP_DEBUG("watchdog:B1, goto hostdownload!");
				queue_delayed_work(gdev->fwu_workqueue, &gdev->fwu_work,
						   msecs_to_jiffies(1000));
			}

			return -EPERM;
		}
	}

	return 0;
}

s32 gcore_touch_event_handler(struct gcore_dev *gdev)
{
	u8 *coor_data = NULL;
	s32 i = 0;
	u8 id = 0;
	u8 status = 0;
	bool touch_end = true;
	u8 checksum = 0;
#ifdef CONFIG_ENABLE_TYPE_B_PROCOTOL
	static unsigned long prev_touch;
#endif
	unsigned long curr_touch = 0;
	s32 input_x = 0;
	s32 input_y = 0;
	int data_size = DEMO_DATA_SIZE;
#if defined(CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM)
	int tpd_res_x = tpd_dts_data.tpd_resolution[0];
	int tpd_res_y = tpd_dts_data.tpd_resolution[1];
	int lcm_res_x = tpd_dts_data.tpd_resolution[0];
	int lcm_res_y = tpd_dts_data.tpd_resolution[1];
#elif defined(CONFIG_TOUCH_DRIVER_RUN_ON_RK_PLATFORM) \
	|| defined(CONFIG_TOUCH_DRIVER_RUN_ON_SPRD_PLATFORM) \
	|| defined(CONFIG_TOUCH_DRIVER_RUN_ON_QCOM_PLATFORM)
	int tpd_res_x = TOUCH_REPORT_X_MAX;
	int tpd_res_y = TOUCH_REPORT_Y_MAX;
	int lcm_res_x = TOUCH_SCREEN_X_MAX;
	int lcm_res_y = TOUCH_SCREEN_Y_MAX;
#endif

#ifdef CONFIG_ENABLE_FW_RAWDATA
	if (gdev->fw_mode == DEMO) {
		data_size = DEMO_DATA_SIZE;
	} else if (gdev->fw_mode == RAWDATA) {
		data_size = RAW_DATA_SIZE;
	} else if (gdev->fw_mode == DEMO_RAWDATA) {
#ifdef CONFIG_TOUCH_DRIVER_INTERFACE_SPI
		data_size = 2048;	/* mtk platform spi transfer len request */
#else
		data_size = DEMO_RAWDATA_SIZE;
#endif
	}
#endif

	if (gcore_bus_read(gdev->touch_data, data_size)) {
		GTP_ERROR("touch data read error.");
		return -EPERM;
	}
#ifdef CONFIG_ENABLE_FW_RAWDATA
	if (gdev->usr_read) {
		gdev->data_ready = true;
		wake_up_interruptible(&gdev->usr_wait);

		if (gdev->fw_mode == RAWDATA) {
			return 0;
		}
	}
#endif

	coor_data = &gdev->touch_data[0];

#if defined(CONFIG_GCORE_AUTO_UPDATE_FW_HOSTDOWNLOAD) \
		&& defined(CONFIG_GCORE_HOSTDOWNLOAD_ESD_PROTECT)
	/* firmware watchdog, rehostdownload */
	if (gcore_hostdownload_esd_protect(gdev)) {
		return 0;
	}
#endif

	checksum = Cal8bitsChecksum(coor_data, DEMO_DATA_SIZE - 1);
	if (checksum != coor_data[DEMO_DATA_SIZE - 1]) {
		GTP_ERROR("checksum error! read:%x cal:%x", coor_data[DEMO_DATA_SIZE - 1], checksum);
		return -EPERM;
	}

#ifdef CONFIG_ENABLE_GESTURE_WAKEUP
	gcore_gesture_event_handler(gdev->input_device, (coor_data[61] >> 3));
#endif

	for (i = 1; i <= GTP_MAX_TOUCH; i++) {
		GTP_DEBUG("i:%d data:%x %x %x %x %x %x", i, coor_data[0], coor_data[1],
			  coor_data[2], coor_data[3], coor_data[4], coor_data[5]);

		if ((coor_data[0] == 0xFF) || (coor_data[0] == 0x00)) {
			coor_data += 6;
			continue;
		}

		touch_end = false;
		id = coor_data[0] >> 3;
		status = coor_data[0] & 0x03;
		if (id >= GTP_MAX_TOUCH) {
			coor_data += 6;
			continue;
		}
		input_x = ((coor_data[1] << 4) | (coor_data[3] >> 4));
		input_y = ((coor_data[2] << 4) | (coor_data[3] & 0x0F));

		GTP_DEBUG("id:%d (x=%d,y=%d)", id, input_x, input_y);
		GTP_DEBUG("tpd_x=%d tpd_y=%d lcm_x=%d lcm_y=%d", tpd_res_x, tpd_res_y, lcm_res_x, lcm_res_y);

		input_x = GTP_TRANS_X(input_x, tpd_res_x, lcm_res_x);
		input_y = GTP_TRANS_Y(input_y, tpd_res_y, lcm_res_y);

		set_bit(id, &curr_touch);

		gcore_touch_down(gdev->input_device, input_x, input_y, id);

		coor_data += 6;

	}

#ifdef CONFIG_ENABLE_TYPE_B_PROCOTOL
	for (i = 1; i <= GTP_MAX_TOUCH; i++) {
		if (!test_bit(i, &curr_touch) && test_bit(i, &prev_touch)) {
			gcore_touch_up(gdev->input_device, i);
		}

		if (test_bit(i, &curr_touch)) {
			set_bit(i, &prev_touch);
		} else {
			clear_bit(i, &prev_touch);
		}

		clear_bit(i, &curr_touch);
	}

	input_report_key(gdev->input_device, BTN_TOUCH, !touch_end);
#else
	if (touch_end) {
		gcore_touch_up(gdev->input_device, 0);
	}
#endif

	input_sync(gdev->input_device);

	return 0;
}

static irqreturn_t tpd_event_handler(int irq, void *dev_id)
{
	struct gcore_dev *gdev = (struct gcore_dev *)dev_id;

	if (mutex_is_locked(&gdev->transfer_lock)) {
		GTP_DEBUG("touch is locked, ignore");
		return IRQ_HANDLED;
	}

	mutex_lock(&gdev->transfer_lock);
	/* don't reset before "if (tpd_halt..."  */
	GTP_DEBUG("tpd_event_handler enter.");

	if (gcore_touch_event_handler(gdev)) {
		GTP_ERROR("touch event handler error.");
	}

	mutex_unlock(&gdev->transfer_lock);

	return IRQ_HANDLED;
}

static irqreturn_t tpd_eint_interrupt_handler(int irq, void *dev_id)
{
	struct gcore_dev *gdev = (struct gcore_dev *)dev_id;
	struct gcore_exp_fn *exp_fn = NULL;
	struct gcore_exp_fn *exp_fn_temp = NULL;
	u8 found = 0;

/* GTP_DEBUG("tpd_eint_interrupt_handler."); */

	if (!list_empty(&fn_data.list)) {
		list_for_each_entry_safe(exp_fn, exp_fn_temp, &fn_data.list, link) {
			if (exp_fn->wait_int == true) {
				exp_fn->event_flag = true;
				found = 1;
				break;
			}
		}
	}

	if (!found) {
		gdev->tpd_flag = 1;
		return IRQ_WAKE_THREAD;
	} else {
		wake_up_interruptible(&gdev->wait);
		return IRQ_HANDLED;
	}

}

static int tpd_irq_registration(struct gcore_dev *gdev)
{
	int ret = 0;
#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM
	struct device_node *node = NULL;
	u32 ints[2] = { 0, 0 };
#endif

	GTP_DEBUG("Device Tree Tpd_irq_registration!");

#if defined(CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM)
	node = of_find_matching_node(node, touch_of_match);
	if (node) {
		of_property_read_u32_array(node, "debounce", ints, ARRAY_SIZE(ints));
		gpio_set_debounce(ints[0], ints[1]);

		gdev->touch_irq = irq_of_parse_and_map(node, 0);
		GTP_DEBUG("Device touch_irq = %d!", gdev->touch_irq);
	} else {
		GTP_ERROR("tpd request_irq can not find touch eint device node!.");
		ret = -1;
	}
#elif defined(CONFIG_TOUCH_DRIVER_RUN_ON_RK_PLATFORM) \
	|| defined(CONFIG_TOUCH_DRIVER_RUN_ON_SPRD_PLATFORM) \
	|| defined(CONFIG_TOUCH_DRIVER_RUN_ON_QCOM_PLATFORM)
	gdev->touch_irq = gpio_to_irq(gdev->irq_gpio);
	if (gdev->touch_irq < 0)
		return gdev->touch_irq;

#if defined(CONFIG_TOUCH_DRIVER_RUN_ON_SPRD_PLATFORM) && defined(CONFIG_GESTURE_SPECIAL_INT)
	gdev->ges_irq = gpio_to_irq(gdev->ges_irq_gpio);
	if (gdev->ges_irq) {
		ret = request_irq(gdev->ges_irq, (irq_handler_t) tpd_eint_interrupt_handler,
				  IRQ_TYPE_LEVEL_LOW | IRQF_ONESHOT, "ges-int", gdev);
		if (!ret) {
			gdev->ges_irq_en = true;
			gdev->gesture_wakeup_en = false;
			gcore_enable_irq_wake(gdev);
			gcore_ges_irq_disable(gdev);
		}
	}
#endif

#endif

	ret = devm_request_threaded_irq(&gdev->bus_device->dev, gdev->touch_irq,
					tpd_eint_interrupt_handler,
					tpd_event_handler,
					IRQF_TRIGGER_RISING | IRQF_ONESHOT, "TOUCH_PANEL-eint", gdev);
	if (ret) {
		GTP_ERROR("tpd request_irq failed: %d", ret);
		return ret;
	}
	return 0;
}

void gcore_gpio_rst_output(int rst, int level)
{

	GTP_DEBUG("gpio rst = %d output level = %d", rst, level);

#if defined(CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM)
	if (level) {
		tpd_gpio_output(rst, 1);
	} else {
		tpd_gpio_output(rst, 0);
	}
#elif defined(CONFIG_TOUCH_DRIVER_RUN_ON_RK_PLATFORM) \
	|| defined(CONFIG_TOUCH_DRIVER_RUN_ON_SPRD_PLATFORM) \
	|| defined(CONFIG_TOUCH_DRIVER_RUN_ON_QCOM_PLATFORM)
	if (level) {
		gpio_direction_output(rst, 1);
	} else {
		gpio_direction_output(rst, 0);
	}

#endif

}

static int gcore_probe_device(void)
{
	u8 id[2] = { 0 };
	u16 chip_id;
	int ret;

	ret = gcore_idm_read_id(id, sizeof(id));
	if (ret)
		return ret;
	chip_id = ((u16)id[0] << 8) | id[1];
	pr_info("gcore: detected SPI touch controller ID 0x%04x\n", chip_id);
	if (chip_id != 0x7003)
		return -ENODEV;
	return 0;
}

s32 gcore_init(struct gcore_dev *gdev)
{
	int data_size = DEMO_DATA_SIZE;

	GTP_DEBUG("gcore touch init.");

	gdev->touch_irq = 0;
	gdev->irq_flag = 1;

	spin_lock_init(&gdev->irq_flag_lock);
	mutex_init(&gdev->transfer_lock);
	init_waitqueue_head(&gdev->wait);

	fn_data.gdev = gdev;
	fn_data.fn_inited = true;
	if (!fn_data.initialized) {
		INIT_LIST_HEAD(&fn_data.list);
		fn_data.initialized = true;
	}

	gdev->rst_output = gcore_gpio_rst_output;
	gdev->irq_enable = gcore_irq_enable;
	gdev->irq_disable = gcore_irq_disable;

#ifdef CONFIG_ENABLE_FW_RAWDATA
	gdev->fw_mode = DEMO;
	init_waitqueue_head(&gdev->usr_wait);
	gdev->usr_read = false;
	gdev->data_ready = false;

	data_size = DEMO_RAWDATA_SIZE;
#endif

	gdev->touch_data = kzalloc(data_size, GFP_KERNEL);
	if (gdev->touch_data == NULL) {
		GTP_ERROR("Allocate touch data mem fail!");
		return -ENOMEM;
	}
/* gcore_gpio_rst_output(gdev->rst_gpio, 1); */

#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM
	tpd_load_status = 1;
#endif

#ifdef CONFIG_GCORE_AUTO_UPDATE_FW_HOSTDOWNLOAD
	gdev->fwu_workqueue = create_singlethread_workqueue("fwu_workqueue");
	if (!gdev->fwu_workqueue) {
		kfree(gdev->touch_data);
		gdev->touch_data = NULL;
		return -ENOMEM;
	}
	INIT_DELAYED_WORK(&gdev->fwu_work, gcore_request_firmware_update_work);
#endif

	return 0;
}

void gcore_deinit(struct gcore_dev *gdev)
{
	struct gcore_exp_fn *exp_fn = NULL;
	struct gcore_exp_fn *exp_fn_temp = NULL;

	if (!list_empty(&fn_data.list)) {
		list_for_each_entry_safe(exp_fn, exp_fn_temp, &fn_data.list, link) {
			if (exp_fn->remove != NULL)
				exp_fn->remove(gdev);
			list_del(&exp_fn->link);
		}
	}
#ifdef CONFIG_GCORE_AUTO_UPDATE_FW_HOSTDOWNLOAD
	if (gdev->fwu_workqueue)
		destroy_workqueue(gdev->fwu_workqueue);
#endif

	kfree(gdev->touch_data);
	
#ifndef CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM
	gcore_free_gpio(gdev);
#endif

	gcore_input_device_deinit(gdev);

	kfree(gdev);
	
}

int gcore_touch_probe(struct gcore_dev *gdev)
{
	int ret;

	GTP_DEBUG("touch probe start");
	ret = gcore_init(gdev);
	if (ret)
		return ret;
	ret = gcore_get_dts_info(gdev);
	if (ret) {
		GTP_ERROR("failed to obtain IRQ/reset GPIOs: %d", ret);
		return ret;
	}
	ret = gcore_input_device_init(gdev);
	if (ret) {
		GTP_ERROR("input init failed: %d", ret);
		return ret;
	}
	msleep(50);
	ret = tpd_irq_registration(gdev);
	if (ret)
		return ret;

	list_add_tail(&p_fwu_fn->link, &fn_data.list);
	if (p_fwu_fn->init) {
		ret = p_fwu_fn->init(gdev);
		if (ret) {
			list_del(&p_fwu_fn->link);
			return ret;
		}
	}
#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_SPRD_PLATFORM
	ret = gcore_sysfs_add_device(&gdev->bus_device->dev);
	if (ret)
		GTP_ERROR("touch sysfs setup failed: %d", ret);
#endif
	return 0;
}

/*-------------------------------------------------*/
/*  Touch Driver I2C and SPI Function              */
/*-------------------------------------------------*/
#if defined(CONFIG_TOUCH_DRIVER_INTERFACE_I2C)

/*
 * I2C address
 * GC7202:0x26(0x78 unuse)
 * GC7271:0x78(0x26 unuse)
 */

struct i2c_client *gcore_i2c_client;

#define GTP_I2C_ADDRESS      0xF0	/* slave address 0x78 << 1 */
static const struct i2c_device_id tpd_i2c_id[] = { {GTP_DRIVER_NAME, 0}, {} };
static unsigned short force[] = { 0, GTP_I2C_ADDRESS, I2C_CLIENT_END, I2C_CLIENT_END };
static const unsigned short *const forces[] = { force, NULL };

s32 gcore_i2c_read(u8 *buffer, s32 len)
{
	s32 data_length = len;
	s32 ret = 0;

	struct i2c_msg msgs[1] = {
		{
		 .addr = gcore_i2c_client->addr,
		 .flags = I2C_M_RD,
		 .buf = buffer,
		 .len = data_length,
#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_RK_PLATFORM
		 .scl_rate = 400000,
#endif
		 },
	};

/*
* According to i2c-mtk.c __mt_i2c_transfer(),mtk i2c always use DMA mode.
* Mtk i2c will copy the buffer to DMA memory automatic. so our buffer needn't
* allocate DMA memory.i2c max transfer size is 4K.
*/
#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM
	if (len > 4096) {
		GTP_ERROR("mtk i2c transfer size limit 4k!");
		return -EPERM;
	}
#endif

	ret = i2c_transfer(gcore_i2c_client->adapter, msgs, 1);
	if (ret != 1) {
		GTP_ERROR("I2C Transfer error!");
		return -EPERM;
	}

	return 0;

}

s32 gcore_i2c_write(u8 *buffer, s32 len)
{
	s32 ret = 0;

	struct i2c_msg msgs = {
		.flags = 0,
		.addr = gcore_i2c_client->addr,
		.len = len,
		.buf = buffer,
#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_RK_PLATFORM
		.scl_rate = 100000,
#endif
	};

/*
* According to i2c-mtk.c __mt_i2c_transfer(),mtk i2c always use DMA mode.
* Mtk i2c will copy the buffer to DMA memory automatic. so our buffer needn't
* allocate DMA memory.i2c max transfer size is 4K.
*/
#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM
	if (len > 4096) {
		GTP_ERROR("mtk i2c transfer size limit 4k!");
		return -EPERM;
	}
#endif

	ret = i2c_transfer(gcore_i2c_client->adapter, &msgs, 1);
	if (ret != 1) {
		GTP_ERROR("I2C Transfer error!");
		return -EPERM;
	}

	return 0;

}

static s32 gcore_i2c_probe(struct i2c_client *client, const struct i2c_device_id *id)
{
	struct gcore_dev *touch_dev = NULL;

	GTP_DEBUG("tpd_i2c_probe start.");

	gcore_i2c_client = client;

	/* GC7371 use rst pin and need init before use */
#ifndef CONFIG_ENABLE_CHIP_TYPE_GC7371
	if (gcore_probe_device()) {
		GTP_ERROR("gcore probe device fail!");
		return -EPERM;
	}
#endif

	touch_dev = kzalloc(sizeof(struct gcore_dev), GFP_KERNEL);
	if (!touch_dev) {
		GTP_ERROR("allocate touch_dev mem fail!");
		return -ENOMEM;
	}

	touch_dev->bus_device = client;

	i2c_set_clientdata(client, touch_dev);

	if (gcore_touch_probe(touch_dev)) {
		GTP_ERROR("touch registration fail!");
		return -EPERM;
	}

	return 0;
}

static int gcore_i2c_remove(struct i2c_client *client)
{
	struct gcore_dev *gdev = i2c_get_clientdata(client);

	gcore_deinit(gdev);

	return 0;
}

static int gcore_i2c_detect(struct i2c_client *client, struct i2c_board_info *info)
{
	strlcpy(info->type, "mtk-tpd", sizeof(info->type));
	return 0;
}

static struct i2c_driver tpd_i2c_driver = {
	.probe = gcore_i2c_probe,
	.remove = gcore_i2c_remove,
	.detect = gcore_i2c_detect,
	.driver.name = GTP_DRIVER_NAME,
	.driver = {
		   .name = GTP_DRIVER_NAME,
		   .of_match_table = tpd_of_match,
		   },
	.id_table = tpd_i2c_id,
	.address_list = (const unsigned short *)forces,
};

#elif defined(CONFIG_TOUCH_DRIVER_INTERFACE_SPI)

struct spi_device *gcore_spi_slave;

/*
* mtk spi use DMA mode when transfer length over 32 bytes.
* out buffer should allocate DMA memory over 32 bytes.
* TODO:put the allocate memory in init or probe will be better.
*/
static s32 gcore_spi_setup_xfer(struct spi_transfer *xfer, u32 len)
{

	xfer->len = len;
	xfer->tx_buf = kzalloc(len, GFP_KERNEL);
	if (xfer->tx_buf == NULL) {
		GTP_ERROR("tx kzalloc fail!");
		return -ENOMEM;
	}

	xfer->rx_buf = kzalloc(len, GFP_KERNEL);
	if (xfer->rx_buf == NULL) {
		GTP_ERROR("rx kzalloc fail!");
		kfree(xfer->tx_buf);
		xfer->tx_buf = NULL;
		return -ENOMEM;
	}
/* memset(xfer->rx_buf, 0, xfer->len); */
/* memset((u8 *)xfer->tx_buf, 0, xfer->len); */

	return 0;

}

 s32 gcore_spi_read(u8 *buffer, s32 len)
{
	struct spi_transfer transfer = { 0 };
	struct spi_message msg;
	int ret;

	if (!buffer || len <= 0)
		return -EINVAL;
	ret = gcore_spi_setup_xfer(&transfer, len);
	if (ret)
		return ret;
	spi_message_init(&msg);
	spi_message_add_tail(&transfer, &msg);
	ret = spi_sync(gcore_spi_slave, &msg);
	if (!ret)
		memcpy(buffer, transfer.rx_buf, len);
	else
		GTP_ERROR("SPI read failed: %d", ret);
	kfree(transfer.rx_buf);
	kfree(transfer.tx_buf);
	return ret;
}

 s32 gcore_spi_write(const u8 *buffer, s32 len)
{
	struct spi_transfer transfer = { 0 };
	struct spi_message msg;
	int ret;

	if (!buffer || len <= 0)
		return -EINVAL;
	ret = gcore_spi_setup_xfer(&transfer, len);
	if (ret)
		return ret;
	memcpy((u8 *)transfer.tx_buf, buffer, len);
	spi_message_init(&msg);
	spi_message_add_tail(&transfer, &msg);
	ret = spi_sync(gcore_spi_slave, &msg);
	if (ret)
		GTP_ERROR("SPI write failed: %d", ret);
	kfree(transfer.rx_buf);
	kfree(transfer.tx_buf);
	return ret;
}

#define SPI_DUMMY  2

 s32 gcore_spi_write_then_read(u8 *txbuf, s32 n_tx, u8 *rxbuf, s32 n_rx)
{
	struct spi_transfer transfer = { 0 };
	struct spi_message msg;
	int total = n_tx + n_rx + SPI_DUMMY;
	int ret;

	if (!txbuf || !rxbuf || n_tx <= 0 || n_rx <= 0)
		return -EINVAL;
	ret = gcore_spi_setup_xfer(&transfer, total);
	if (ret)
		return ret;
	memcpy((u8 *)transfer.tx_buf, txbuf, n_tx);
	spi_message_init(&msg);
	spi_message_add_tail(&transfer, &msg);
	ret = spi_sync(gcore_spi_slave, &msg);
	if (!ret)
		memcpy(rxbuf, transfer.rx_buf + n_tx + SPI_DUMMY, n_rx);
	else
		GTP_ERROR("SPI combined transfer failed: %d", ret);
	kfree(transfer.rx_buf);
	kfree(transfer.tx_buf);
	return ret;
}

static int gcore_spi_config(struct spi_device *spi)
{
	spi->mode = SPI_MODE_0;
	spi->bits_per_word = 8;
	spi->max_speed_hz = 5000000;
	return spi_setup(spi);
}

static int gcore_spi_probe(struct spi_device *slave)
{
	struct gcore_dev *touch_dev;
	int ret;

	gcore_spi_slave = slave;
	ret = gcore_spi_config(slave);
	if (ret)
		return ret;
	ret = gcore_probe_device();
	if (ret) {
		dev_err(&slave->dev, "unsupported or unreadable touch controller; GC7202 ID 0x7003 required: %d\n", ret);
		return ret;
	}
	touch_dev = kzalloc(sizeof(*touch_dev), GFP_KERNEL);
	if (!touch_dev)
		return -ENOMEM;
	touch_dev->bus_device = slave;
	spi_set_drvdata(slave, touch_dev);
	ret = gcore_touch_probe(touch_dev);
	if (ret) {
		dev_err(&slave->dev, "touch initialization failed: %d\n", ret);
		gcore_deinit(touch_dev);
		spi_set_drvdata(slave, NULL);
		return ret;
	}
	dev_info(&slave->dev, "GC7202 touch driver initialized\n");
	return 0;
}

static void gcore_spi_remove(struct spi_device *slave)
{
	struct gcore_dev *gdev = spi_get_drvdata(slave);
	if (gdev)
		gcore_deinit(gdev);
	spi_set_drvdata(slave, NULL);
}

static const struct spi_device_id tpd_spi_id[] = {
	{ GTP_DRIVER_NAME, 0 },
	{ }
}; = { GTP_DRIVER_NAME, 0 };

static struct spi_driver tpd_spi_driver = {
	.probe = gcore_spi_probe,
	.id_table = tpd_spi_id,
	.driver = {
		   .name = GTP_DRIVER_NAME,
		   .of_match_table = tpd_of_match,
		   },
	.remove = gcore_spi_remove,
};

#endif /* CONFIG_TOUCH_DRIVER_INTERFACE_I2C */

s32 gcore_bus_read(u8 *buffer, s32 len)
{
#if defined(CONFIG_TOUCH_DRIVER_INTERFACE_I2C)
	return gcore_i2c_read(buffer, len);
#elif defined(CONFIG_TOUCH_DRIVER_INTERFACE_SPI)
	return gcore_spi_read(buffer, len);
#endif

}

EXPORT_SYMBOL(gcore_bus_read);

s32 gcore_bus_write(const u8 *buffer, s32 len)
{
#if defined(CONFIG_TOUCH_DRIVER_INTERFACE_I2C)
	return gcore_i2c_write((u8 *) buffer, len);
#elif defined(CONFIG_TOUCH_DRIVER_INTERFACE_SPI)
	return gcore_spi_write(buffer, len);
#endif

}

EXPORT_SYMBOL(gcore_bus_write);

int gcore_touch_bus_init(void)
{
	GTP_DEBUG("touch_bus_init start.");

#if defined(CONFIG_TOUCH_DRIVER_INTERFACE_I2C)
	return i2c_add_driver(&tpd_i2c_driver);
#elif defined(CONFIG_TOUCH_DRIVER_INTERFACE_SPI)

#if 0
#ifdef CONFIG_TOUCH_DRIVER_RUN_ON_MTK_PLATFORM
#ifdef CONFIG_MTK_LEGACY_PLATFORM
	spi_register_board_info(spi_board_devs, ARRAY_SIZE(spi_board_devs));
#endif
#endif
#endif

	return spi_register_driver(&tpd_spi_driver);
#endif

}

void gcore_touch_bus_exit(void)
{
#if defined(CONFIG_TOUCH_DRIVER_INTERFACE_I2C)
	i2c_del_driver(&tpd_i2c_driver);
#elif defined(CONFIG_TOUCH_DRIVER_INTERFACE_SPI)
	spi_unregister_driver(&tpd_spi_driver);
#endif

}

/*
 * devinfo.c
 *
 *
 * Copyright (C) 2020-2028, Huizhou Dxdragon Limited.
 * Authors: SW 
 *		hyangde@dxdragon.cn
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/async.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/gpio.h>
#include <linux/types.h>
#include <linux/fs.h>
#include <linux/buffer_head.h>
#include <linux/device.h>
#include <linux/pm_wakeup.h>
#include <linux/seq_file.h>
#include <linux/proc_fs.h>
//#include "../../../../vendor/qcom/opensource/display-drivers/msm/dsi/dsi_panel.h"


#define DEV_INFO "dev_info"

#define DEVICE_NUM 3
#define DEVICE_MAX_LEN 64

char devices[DEVICE_NUM][DEVICE_MAX_LEN] = {"TP_", "LCD_", "Battery_"};

struct proc_dir_entry *dev_info = NULL;

int set_device_info(int type, char *info, int len)
{ 
	int i;
	i = type;
	if(len <= DEVICE_MAX_LEN){
		switch (type) {
			case 0:
				printk("%s: set tp dev info!\n", __func__);
				strncpy(devices[i]+3, info, len);
				break;
			case 1:
				printk("%s: set lcd dev info!\n", __func__);
				strncpy(devices[i]+4, info, len);
				break;
			case 2:
				printk("%s: set Battery dev info!\n", __func__);
				strncpy(devices[i]+8, info, len);
				break;
			default:
				return -ENODEV;
		}
	}
	return 0;
}
// Begin: add by ylongbin to export interface tp lcd driver set lcd info on 230103
 void set_lcd_devices_info_hehui(char *lcd_info)
 {
    if (lcd_info == NULL) {
	   printk(KERN_ERR "%s lcd_info is NULL, fail to get lcd info\n", __func__);
	   return ;
	}   
     strncpy(devices[1]+4, lcd_info, strlen(lcd_info));
 }
 EXPORT_SYMBOL(set_lcd_devices_info_hehui);

// End: add by ylongbin to export interface tp lcd driver set lcd info on 230103
// Begin: add by ylongbin to export interface to tp driver set tp info on 230103
 void set_tp_devices_info_fts(char *tp_info)
 {
    if (tp_info == NULL) {
     		printk(KERN_ERR "%s tp_info is NULL, fail to get tp info\n", __func__);
              return ;
              }
     strncpy(devices[0]+3, tp_info, strlen(tp_info));
 }
 EXPORT_SYMBOL(set_tp_devices_info_fts);
                                                         
//End: add by ylongbin to export interface to tp driver set tp info on 230103
//Begin: add by hyangde to export interface to tp driver set tp info on 211102
void set_tp_devices_info_goodix(char *tp_info)
{
	if (tp_info == NULL) {
		printk(KERN_ERR "%s tp_info is NULL, fail to get tp info\n", __func__);
		return ;
	}
	strncpy(devices[0]+3, tp_info, strlen(tp_info));
}
EXPORT_SYMBOL(set_tp_devices_info_goodix);

void set_tp_devices_info_chsc(char *tp_info)
{
	if (tp_info == NULL) {
		printk(KERN_ERR "%s tp_info is NULL, fail to get tp info\n", __func__);
		return ;
	}
	strncpy(devices[0]+3, tp_info, strlen(tp_info));
}
EXPORT_SYMBOL(set_tp_devices_info_chsc);
// End: add by hyangde to export interface to tp driver set tp info on 211102

// Begin: add by hyangde for phenix battery on 220412
void set_battery_devices_info_phenix(const char *battery_info)
{
	printk(KERN_ERR "HYD: %s set_battery_devices_info_phenix enter\n", __func__);
	if (battery_info == NULL) {
		printk(KERN_ERR "%s battery_info is NULL, fail to get battery info\n", __func__);
		return ;
	}
	strncpy(devices[2]+8, battery_info, strlen(battery_info));
}
EXPORT_SYMBOL(set_battery_devices_info_phenix);
// End: add by hyangde for phenix battery on 220412

// declare to use by hyangde on 211102

//extern void get_lcd_devices_info(char *lcd_info);


//extern void get_battery_devices_info(char *batt_info);

static int devinfo_read(struct seq_file *m, void *v) {

	size_t count = 0;

	int i;
	char *temp_buf = NULL;
	//char *tem[50];
	printk("%s enter\n", __func__);
	//get_lcd_devices_info(devices[1]+4);
	//get_battery_devices_info(devices[2]+8);
	temp_buf = kzalloc(1024, GFP_KERNEL);
	if (!temp_buf) {
		printk("%s: allocate memory failed!\n", __func__);
		return 0;
	}

	for (i = 0; i < DEVICE_NUM; i++)
	{
		count += sprintf(temp_buf+count, "%s\n", devices[i]);
	}

	seq_printf(m, temp_buf);

	if (temp_buf != NULL) {
		kfree(temp_buf);
		temp_buf = NULL;
	}

	return 0;
}

static int devinfo_proc_open(struct inode *inode, struct  file *file) {
  return single_open(file, devinfo_read, NULL);
}

static const struct proc_ops devinfo_proc_fops = {
  .proc_open = devinfo_proc_open,
  .proc_read = seq_read,
  .proc_lseek = seq_lseek,
  .proc_release = single_release,
};

static int __init devinfo_init(void)
{
	//memset(devices_info, 0, sizeof(devices_info));
	printk(KERN_DEBUG "%s\n", __func__);
	dev_info = proc_create(DEV_INFO, 0644, NULL, &devinfo_proc_fops);
	if (dev_info == NULL) {
		printk(" %s: proc dev info file create failed!\n", __func__);
		return -ENOMEM;
	}
    return 0;
}
static void __exit devinfo_exit(void)
{
	//proc_remove(dev_info);
    remove_proc_entry(DEV_INFO,NULL);
	printk(KERN_DEBUG "%s\n", __func__);
}
module_init(devinfo_init);
module_exit(devinfo_exit);
MODULE_AUTHOR("hyangde");
MODULE_DESCRIPTION("devices information collect");
MODULE_LICENSE("GPL");

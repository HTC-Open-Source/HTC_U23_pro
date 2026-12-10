/**
 * @file   rx1619.c
 * @author  <colin>
 * @date   2020-05-09
 *
 * @brief
 *
 *
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/sched.h>
#include <linux/i2c.h>
#include <linux/sysfs.h>
#include <linux/power_supply.h>
#include <asm/unaligned.h>
#include <linux/of_gpio.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/interrupt.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/ioctl.h>
#include <asm/uaccess.h>
#include "rx1619.h"
#include <asm/string.h>

#define rx1619_DRIVER_NAME      "rx1619"

/* used registers define */
#define REG_CEP_VALUE        0x0008
#define REG_RX_VOUT          0x0009
#define REG_RX_VRECT         0x000a
#define REG_RX_IOUT          0x000b

#define MIN_VOUT             4000
#define MAX_VOUT             21000

static struct rx1619_chg *g_chip;
static u8 g_fw_boot_id = 0;
static u8 g_fw_rx_id;
static u8 g_fw_tx_id;
static u8 g_hw_id_h,g_hw_id_l;

bool rx1619_check_i2c_is_ok(struct rx1619_chg *chip);

struct rx1619_chg {
	char *name;
	struct i2c_client *client;
	struct device *dev;
	struct regmap       *regmap;

	unsigned int irq_gpio;
	unsigned int wl_txon_gpio;
	unsigned int vdd_boots_en_gpio;
	unsigned int wls_det_gpio;

	struct delayed_work    delay_irq_enable_work;
	struct delayed_work    wireless_int_work;
	struct delayed_work    chg_monitor_work;
	struct delayed_work    FW_download_work;
	struct delayed_work    wireless_det_work;
	struct mutex    wireless_chg_lock;
	struct mutex    wireless_chg_int_lock;
	struct mutex    wireless_fw_download_lock;
	struct mutex    i2c_rw_lock;

	struct power_supply    *wip_psy;
	struct power_supply    *bat_psy;
	struct power_supply_desc    wip_psy_d;

	bool txon;
	bool is_fw_update;

	int target_current;
	bool is_charging_mode;
	u8 step_count;
	u8 temp_count;
	u8 fw_download_retry;
};


bool get_wls_det_gpio_val(void)
{
	return  !g_chip->is_fw_update && gpio_get_value_cansleep(g_chip->wls_det_gpio);
}
EXPORT_SYMBOL(get_wls_det_gpio_val);

void Vout_enable(struct rx1619_chg *chip,bool enable)
{
	union power_supply_propval pval = {0, };
	int ret;
	
	if(!g_chip->wip_psy)
			g_chip->wip_psy = power_supply_get_by_name("wireless");
	
	if(enable)
	{
		gpio_direction_output(chip->vdd_boots_en_gpio, 1);
		msleep(20);
		gpio_direction_output(chip->wl_txon_gpio, 1);
		
		if(g_chip->wip_psy != NULL)
		{
			pval.intval = 0;
			ret = power_supply_set_property(g_chip->wip_psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,&pval);
			if (ret < 0)
		  		dev_info(g_chip->dev,"psy icl fail(%d)\n",ret);	
		}
		
	       msleep(100);
		   
	} else {
	
		gpio_direction_output(chip->wl_txon_gpio, 0);
		msleep(20);
		gpio_direction_output(chip->vdd_boots_en_gpio, 0);
		
		if(g_chip->wip_psy != NULL)
		{		
			pval.intval = 850; //wls ICL set to 850mA
			ret = power_supply_set_property(g_chip->wip_psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,&pval);
			if (ret < 0)
	  			dev_info(g_chip->dev,"psy icl fail(%d)\n",ret);
		}
	}

	dev_err(chip->dev, "[rx1619] [%s] Vout_enable = %d \n", __func__,enable);
}

static int rx1619_read(struct rx1619_chg *chip, u8 *val, u16 addr)
{
	unsigned int temp;
	int rc;

	rc = regmap_read(chip->regmap, addr, &temp);
	if (rc >= 0) {
		*val = (u8)temp;
		//dev_err(chip->dev, "[rx1619] [%s] [0x%04x] = [0x%x] \n", __func__, addr, *val);
	}

	return rc;
}


static int rx1619_write(struct rx1619_chg *chip, u8 val, u16 addr)
{	

	return regmap_write(chip->regmap, addr, val);
}


static int rx1619_read_buffer(struct rx1619_chg *chip, u8 *buf, u16 addr, u32 size)
{
    return regmap_bulk_read(chip->regmap, addr, buf, size);
}

/*
static int rx1619_write_buffer(struct rx1619_chg *chip, u8 *val, u16 addr, u32 size)
{
    return regmap_bulk_write(chip->regmap, addr, val, size);
}*/


/*
reverse charging function
*/
unsigned int rx1619_start_tx_function(struct rx1619_chg *chip)
{
	u16 ret = 0;

	u8 data = 0;
	
	ret = rx1619_write(chip, 0x20, 0x000d); //0x10 rx, 0x20 tx
	dev_info(chip->dev, "[%s] ret = %d\n", __func__, ret);
	mdelay(10);
	ret = rx1619_write(chip, 0x07, 0x000d); //0x10 rx, 0x20 tx
	dev_info(chip->dev, "[%s] ret = %d\n", __func__, ret);

	rx1619_read(chip, &data, 0x000d);
	dev_info(chip->dev, "[%s] 0x000d = %d\n", __func__, data);

	rx1619_read(chip, &data, 0x0023);
	dev_info(chip->dev, "[%s] 0x0023 = %d\n", __func__, data);
	
	return ret;
}


unsigned int rx1619_disable_tx_function(struct rx1619_chg *chip)
{
	u16 ret = 0;

	u8 data = 0;

	ret = rx1619_write(chip, 0x10, 0x000d); //0x10 rx, 0x20 tx
	dev_info(chip->dev, "[%s] ret = %d\n", __func__, ret);
	mdelay(10);
	ret = rx1619_write(chip, 0x07, 0x000d); //0x10 rx, 0x20 tx
	dev_info(chip->dev, "[%s] ret = %d\n", __func__, ret);

	rx1619_read(chip, &data, 0x000d);
	dev_info(chip->dev, "[%s] 0x000d = %d\n", __func__, data);

	rx1619_read(chip, &data, 0x0023);
	dev_info(chip->dev, "[%s] 0x0023 = %d\n", __func__, data);
	
	return ret;
}

unsigned int rx1619_is_tx_mode(struct rx1619_chg *chip)
{
	u8 data = 0;

	rx1619_read(chip, &data, 0x000d);
	dev_info(chip->dev, "[%s] data = %d\n", __func__, data);
	if (data == 0x20)
		return 1;
	else
		return 0;
}


unsigned int rx1619_get_cep_value(struct rx1619_chg *chip)
{
	u8 data = 0;

	rx1619_read(chip, &data, REG_CEP_VALUE);//cep-0x0008
	dev_info(chip->dev, "[%s] cep value=0x%x \n",
				__func__, data);

	return data;
}


unsigned int rx1619_get_rx_vrect(struct rx1619_chg *chip)
{
	u16 vrect = 0;
	u8  data = 0;

	rx1619_read(chip, &data, 0x000A);//vrect-0x000A
	vrect = (data*27500) >> 8;
	dev_err(chip->dev, "[rx1619] [%s] data=%d, Vrect=%d mV \n",
				__func__, data, vrect);

	return vrect;
}

unsigned int rx1619_get_rx_vout(struct rx1619_chg *chip)
{
	u16 vout = 0;
	u8  data = 0;

	rx1619_read(chip, &data, 0x0009);//vout-0x0009
	vout = (int)(data*22500) >> 8;
	dev_err(chip->dev, "[rx1619] [%s] data=%d, Vout=%d mV \n",
				__func__, data, vout);

	return vout;
}

unsigned int rx1619_get_rx_iout(struct rx1619_chg *chip)
{
	u16 iout = 0;
	u8  data = 0;

	rx1619_read(chip, &data, 0x000B);//Iout-0x000B
	iout = (int)(data*2500) >> 8;
	dev_err(chip->dev, "[rx1619] [%s] data=%d, iout=%d mA \n",
				__func__, data, iout);

	return iout;
}


int rx1619_set_vout(struct rx1619_chg *chip, int volt)
{
	u8 value_h,value_l,ret;
	u16 vout_set,vrect_set;

	if ((volt < MIN_VOUT) && (volt > MAX_VOUT))
	{
		volt = 6000;  //6V
	}

	dev_info(chip->dev, "[rx1619] [%s] volt = %d \n", __func__, volt);

	vout_set = (u16)((volt*3352) >> 16);//(u16)(volt*1023/20000)
	vrect_set = (u16)(((volt+150)*2438) >> 16);//((volt+200)*1023/27500)

	value_h = (u8)(vout_set >> 8);
	value_l = (u8)(vout_set & 0xFF);
	ret = rx1619_write(chip, value_h, 0x0001);
	ret = rx1619_write(chip, value_l, 0x0002);

	value_h = (u8)(vrect_set >> 8);
	value_l = (u8)(vrect_set & 0xFF);
	ret = rx1619_write(chip, value_h, 0x0003);
	ret = rx1619_write(chip, value_l, 0x0004);

	ret = rx1619_write(chip, 0x80, 0x0000);
	ret = rx1619_write(chip, 0x55, 0x000C);

	return ret;
}


/****************************/
static bool rx1619_req_checksum_and_fw_version(struct rx1619_chg *chip, u8 *boot_check_sum, u8 *rx_check_sum, u8 *tx_check_sum,
							u8 *boot_ver, u8 *rx_ver, u8 *tx_ver)
{
	u8 read_buffer1[4];
	u8 read_buffer2[5];

	Vout_enable(chip,1);

	if (!rx1619_check_i2c_is_ok(chip)) {
		dev_err(chip->dev, "rx1619 i2c error! \n");
		Vout_enable(chip,0);
		return false;
	}

	rx1619_write(g_chip, 0x21, 0x000d);
	msleep(20);

	rx1619_read_buffer(chip, read_buffer1, 0x0008, 3);
	dev_info(g_chip->dev, "check sum value: 0x0008,9,a = 0x%x,0x%x,0x%x \n", read_buffer1[0], read_buffer1[1], read_buffer1[2]);
	rx1619_read_buffer(chip, read_buffer2, 0x0020, 5);
	dev_info(g_chip->dev, "0x0020,21,22,23,24 = 0x%x,0x%x,0x%x,0x%x,0x%x \n", 
				read_buffer2[0], read_buffer2[1], read_buffer2[2], read_buffer2[3], read_buffer2[4]);


	*boot_check_sum = read_buffer1[0];
	*rx_check_sum = read_buffer1[1];
	*tx_check_sum = read_buffer1[2];
	*boot_ver = read_buffer2[2];
	*rx_ver = read_buffer2[1];
	*tx_ver = read_buffer2[0];

	g_fw_boot_id = *boot_ver;
	g_fw_rx_id = *rx_ver;
	g_fw_tx_id = *tx_ver;
	g_hw_id_h = read_buffer2[3];
	g_hw_id_l = read_buffer2[4];

	Vout_enable(chip,0);
	
	return true;
}


bool rx1619_check_i2c_is_ok(struct rx1619_chg *chip)	
{
	u8 read_data = 0;

	rx1619_write(chip, 0x88, 0x0000);
	msleep(10);
	rx1619_read(chip, &read_data, 0x0000);

	if (read_data == 0x88) {
		return true;
	} else {
		return false;
	}
}


static int rx1619_load_fw(struct rx1619_chg *chip)
{
	int ret;
	int i,j=0;
	int fw_lengh = 0;
	u8 busy,read_data;

	dev_err(chip->dev, "[rx1619] [%s] enter \n", __func__);

	ret = rx1619_write(chip, 0x69, 0x2017);
	ret = rx1619_write(chip, 0x96, 0x2017);
	ret = rx1619_write(chip, 0x66, 0x2017);
	ret = rx1619_write(chip, 0x99, 0x2017);
	ret = rx1619_write(chip, 0xff, 0x2018);
	ret = rx1619_write(chip, 0xff, 0x2019);
	ret = rx1619_write(chip, 0x5a, 0x0001);
	ret = rx1619_write(chip, 0xa5, 0x0003);

	ret = rx1619_write(chip, 0x10, 0x1000);
	ret = rx1619_write(chip, 0x3e, 0x1130);
	msleep(10);
	ret = rx1619_write(chip, 0x00, 0x0010);
	ret = rx1619_write(chip, 0x00, 0x0011);

	ret = rx1619_write(chip, 0x01, 0x0017);
	ret = rx1619_write(chip, 0x30, 0x1000);

	ret = rx1619_write(chip, 0x5a, 0x001a);

	fw_lengh = sizeof(fw_data);
	dev_err(chip->dev, "[rx1619] [%s] fw_lengh = %d \n", __func__, fw_lengh);

	for (i = 0; i < sizeof(fw_data); i += 4) {
		ret = rx1619_write(chip, fw_data[i+3], 0x0012);
		for(j = 0; j < 30; j++) {//the maximum delay time is 3ms (100us*30)
			ret = rx1619_read(chip, &read_data, 0x001b);
			busy = (read_data & 0x80) >> 7; 
			if (busy == 0) {	
				break;	
			}	
			udelay(100);
		}
		ret = rx1619_write(chip, fw_data[i+2], 0x0012);
		for(j = 0; j < 30; j++) {//the maximum delay time is 3ms (100us*30)
			ret = rx1619_read(chip, &read_data, 0x001b);
			busy = (read_data & 0x80) >> 7; 
			if (busy == 0) {	
				break;	
			}	
			udelay(100);
		}
		ret = rx1619_write(chip, fw_data[i+1], 0x0012);
		for(j = 0; j < 30; j++) {//the maximum delay time is 3ms (100us*30)
			ret = rx1619_read(chip, &read_data, 0x001b);
			busy = (read_data & 0x80) >> 7; 
			if (busy == 0) {	
				break;	
			}	
			udelay(100);	
		}
		ret = rx1619_write(chip, fw_data[i+0], 0x0012);
		for(j = 0; j < 30; j++) {//the maximum delay time is 3ms (100us*30)
			ret = rx1619_read(chip, &read_data, 0x001b);
			busy = (read_data & 0x80) >> 7; 
			if (busy == 0) {	
				break;	
			}	
			udelay(100);	
		}									            
	}

	ret = rx1619_write(chip, 0x00, 0x001a);
	ret = rx1619_write(chip, 0x00, 0x0017);

	ret = rx1619_write(chip, 0x00, 0x2018);
	ret = rx1619_write(chip, 0x00, 0x2019);

	ret = rx1619_write(chip, 0x00, 0x0001);
	ret = rx1619_write(chip, 0x00, 0x0003);

	ret = rx1619_write(chip, 0x55, 0x2017);

	dev_err(chip->dev, "[rx1619] [%s] end \n", __func__);

	return ret;
}

#if 0
static bool rx1619_check_fw(struct rx1619_chg *chip)
{
	int ret;
	u16 addr = 0;
	unsigned int i,j = 0;
	unsigned char buf[2] = {0, 0};
	unsigned char read_buf[4] = {0, 0, 0, 0};
	u32 success_count = 0;
	u32 fw_data_lenth = sizeof(fw_data);

	ret = rx1619_write(chip, 0x69, 0x2017);
	ret = rx1619_write(chip, 0x96, 0x2017);
	ret = rx1619_write(chip, 0x66, 0x2017);
	ret = rx1619_write(chip, 0x99, 0x2017);
	ret = rx1619_write(chip, 0xff, 0x2018);
	ret = rx1619_write(chip, 0xff, 0x2019);
	ret = rx1619_write(chip, 0x5a, 0x0001);
	ret = rx1619_write(chip, 0xa5, 0x0003);

	mdelay(10);

	ret = rx1619_write(chip, 0x01, 0x0017);

	for (i = 0; i < fw_data_lenth; i += 4) {
		buf[0] = (u8)(addr >> 8);
		buf[1] = (u8)(addr & 0xff);

		ret = rx1619_write(chip, buf[0], 0x0010);
		ret = rx1619_write(chip, buf[1], 0x0011);

		addr++;

		ret = rx1619_write(chip, 0x02, 0x0018);
		ret = rx1619_write(chip, 0x00, 0x0018);

		rx1619_read(chip, &read_buf[3], 0x0013);
		rx1619_read(chip, &read_buf[2], 0x0014);
		rx1619_read(chip, &read_buf[1], 0x0015);
		rx1619_read(chip, &read_buf[0], 0x0016);

		if ((read_buf[0] == fw_data[i+0]) &&
			(read_buf[1] == fw_data[i+1]) &&
			(read_buf[2] == fw_data[i+2]) &&
			(read_buf[3] == fw_data[i+3])) {
			success_count++;
		} else {
			j++;
			#if 0
			if(j<3)
			{
				dev_err(chip->dev, "%s i=%d read_buf[0]=0x%x, read_buf[1]=0x%x,read_buf[2]=0x%x, read_buf[3]=0x%x  \n", 
							__func__, i, read_buf[0],read_buf[1],read_buf[2],read_buf[3]);
				dev_err(chip->dev, "%s i=%d fw_data[i+0]=0x%x, fw_data[i+1]=0x%x,fw_data[i+2]=0x%x, fw_data[i+3]=0x%x  \n", 
							__func__, i, fw_data[i+0],fw_data[i+1],fw_data[i+2],fw_data[i+3]);
			}
			#endif
			// if error addr >= 50, new IC 
			if (j >= 50)
				goto check_fw_end;
		}
	}

check_fw_end:
	ret = rx1619_write(chip, 0x00, 0x0017);
	ret = rx1619_write(chip, 0x00, 0x2018);
	ret = rx1619_write(chip, 0x00, 0x2019);
	ret = rx1619_write(chip, 0x00, 0x0001);
	ret = rx1619_write(chip, 0x00, 0x0003);
	ret = rx1619_write(chip, 0x55, 0x2017);

	dev_err(chip->dev, "%s error_conut= %d, success_count=%d \n", __func__, j, success_count);

	if (fw_data_lenth == (success_count*4)) {
		return true;
	} else {
		return false;
	}
}
#endif
bool rx1619_onekey_download_firmware(struct rx1619_chg *chip)
{
	bool status = true;
	dev_err(chip->dev, "[rx1619] [%s] enter \n", __func__);
	Vout_enable(chip,1);
	if (!rx1619_check_i2c_is_ok(chip)) {
		dev_err(chip->dev, "rx1619 i2c error! \n");
		Vout_enable(chip,0);
		return false;
	}

	rx1619_load_fw(chip);

	//status = rx1619_check_fw(chip);
	msleep(20);
	Vout_enable(chip,0);
	msleep(100);
	dev_err(chip->dev, "[rx1619] [%s] exit \n", __func__);

	return status;
}


void rx1619_dump_reg(void)
{
	u8 data[32] = {0};

	rx1619_read(g_chip, &data[0], 0x0000);
	rx1619_read(g_chip, &data[1], 0x0001);
	rx1619_read(g_chip, &data[2], 0x0002);
	rx1619_read(g_chip, &data[3], 0x0003);
	rx1619_read(g_chip, &data[4], 0x0004);
	rx1619_read(g_chip, &data[5], 0x0005);
	rx1619_read(g_chip, &data[6], 0x0008);
	rx1619_read(g_chip, &data[7], 0x0009);
	rx1619_read(g_chip, &data[8], 0x000A);
	rx1619_read(g_chip, &data[9], 0x000B);
	rx1619_read(g_chip, &data[10], 0x000C);
	rx1619_read(g_chip, &data[11], 0x000D);
	rx1619_read(g_chip, &data[12], 0x0020);
	rx1619_read(g_chip, &data[13], 0x0021);
	rx1619_read(g_chip, &data[14], 0x0022);
	rx1619_read(g_chip, &data[15], 0x0023);
	rx1619_read(g_chip, &data[16], 0x0024);

	dev_info(g_chip->dev, "reave--[rx1619] [%s] REG:0x0000=0x%x\n",
					__func__, data[0]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0001=0x%x\n",
					__func__, data[1]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0002=0x%x\n",
					__func__, data[2]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0003=0x%x\n",
					__func__, data[3]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0004=0x%x\n",
					__func__, data[4]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0005=0x%x\n",
					__func__, data[5]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0008=0x%x\n",
					__func__, data[6]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0009=0x%x\n",
					__func__, data[7]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x000A=0x%x\n",
					__func__, data[8]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x000B=0x%x\n",
					__func__, data[9]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x000C=0x%x\n",
					__func__, data[10]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x000D=0x%x\n",
					__func__, data[11]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0020=0x%x\n",
					__func__, data[12]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0021=0x%x\n",
					__func__, data[13]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0022=0x%x\n",
					__func__, data[14]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0023=0x%x\n",
					__func__, data[15]);
	dev_info(g_chip->dev, "[rx1619] [%s] REG:0x0024=0x%x\n",
					__func__, data[16]);
}

enum wls_mode {
	wls_bpp_mode,
	wls_epp_mode,
};

#define wls_current_step 50    //50mA  step

static void rx_monitor_work(struct work_struct *work)
{
	struct rx1619_chg *chip =
		 container_of(work, struct rx1619_chg,
					chg_monitor_work.work);
	union power_supply_propval pval = {0, };
	u8  ret;
	
	mutex_lock(&chip->wireless_chg_lock);
	
	if(!chip->wip_psy)
			chip->wip_psy = power_supply_get_by_name("wireless");

	if(!chip->bat_psy)
			chip->bat_psy = power_supply_get_by_name("battery");

	pval.intval = wls_current_step * chip->temp_count ;
	
	dev_err(chip->dev, "[rx1619] [%s] current input set : %d mA\n", __func__,pval.intval);
	
	if(chip->wip_psy != NULL) {
		ret = power_supply_set_property(chip->wip_psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,&pval);
		if (ret < 0)
	  		dev_info(chip->dev,"psy icl fail(%d)\n",ret);
	}

	if(chip->temp_count == chip->step_count)
	{
		power_supply_changed(chip->wip_psy);
		power_supply_changed(chip->bat_psy);
		dev_err(chip->dev, "[rx1619] [%s] Target power has been reached,cancel_delayed_work and power_supply_changed\n", __func__);
	}else{
		chip->temp_count = chip->temp_count + 1;
		schedule_delayed_work(&chip->chg_monitor_work, msecs_to_jiffies(100));
	}

	mutex_unlock(&chip->wireless_chg_lock);
}

void rx1619_select_charging_parameter(struct rx1619_chg *chip,u8 *buf)
{
	u8 wls_mode,wls_power; 
	
	chip->is_charging_mode = buf[0]==0x01?true:false;

	wls_mode = (buf[1] & 0x80) >> 7;
	wls_power = buf[1] & 0x0f;

	if(chip->is_charging_mode)
	{
		switch(wls_mode)
		{
			case wls_bpp_mode:
				chip->target_current = 650 ;
				chip->step_count = chip->target_current / wls_current_step;
			break;
			
			case wls_epp_mode:
				if(wls_power < 10){
					chip->target_current = 450 ;
					chip->step_count = chip->target_current / wls_current_step;
				} else if(wls_power == 10) {
					chip->target_current = 700 ;
					chip->step_count = chip->target_current / wls_current_step;
				} else if(wls_power > 10 && wls_power <15) {
					chip->target_current = 800 ;
					chip->step_count = chip->target_current / wls_current_step;
				}else if(wls_power == 15) {
					chip->target_current = 900 ;
					chip->step_count = chip->target_current / wls_current_step;
				}					
			break;

			default :
				dev_err(chip->dev, "[rx1619] [%s] wls_mode unkonw type\n", __func__);
			break;
		}
	}


	dev_err(chip->dev, "[rx1619] [%s] is_charging_mode = %d, wls_mode  = %d, wls_power = %d\n", __func__,chip->is_charging_mode,wls_mode,wls_power);
	dev_err(chip->dev, "[rx1619] [%s] target_current = %d, step_count  = %d\n", __func__,chip->target_current,chip->step_count);
}

//start debug
void write_cmd_d(struct rx1619_chg *chip, u8 val)
{
	static u8 cmd_d;

	cmd_d &= 0x20;
	cmd_d |= val;
	cmd_d ^= 0x20;
	rx1619_write(chip, cmd_d, 0x000D);
	dev_err(chip->dev, "[rx1619] cmd_d=0x%x \n", cmd_d);
}

void rtx_clear_int(struct rx1619_chg *chip)
{
	rx1619_write(chip, 0xff, 0x0001);
	rx1619_write(chip, 0xff, 0x0000);
	write_cmd_d(chip, 0x08);
}
//end debug

static void rx1619_wireless_int_work(struct work_struct *work)
{
	struct rx1619_chg *chip = container_of(work, struct rx1619_chg, wireless_int_work.work);
	u8 read_buffer[5];

	u8 reg_00,reg_0a,reg_0b;
	
	mutex_lock(&chip->wireless_chg_int_lock);
	
	if (!rx1619_check_i2c_is_ok(chip) ) {
		dev_err(chip->dev, "rx1619 i2c error  ! \n");
		{
			mutex_unlock(&chip->wireless_chg_int_lock);
			return ;
		}
	}
	rx1619_read_buffer(chip, read_buffer, 0x0020, 5);
	dev_err(g_chip->dev, "0x0020,21,22,23 24= 0x%x,0x%x,0x%x,0x%x,0x%x \n", 
			read_buffer[0], read_buffer[1], read_buffer[2], read_buffer[3],read_buffer[4]);
	
	rx1619_read(chip, &reg_00, 0x0000);
	rx1619_read(chip, &reg_0a, 0x000a);
	rx1619_read(chip, &reg_0b, 0x000b);
	dev_err(g_chip->dev, "0x000,0a,0b= 0x%x,0x%x,0x%x \n", 
			reg_00,reg_0a,reg_0b);
			
	rx1619_write(g_chip, 0xAA, 0x000c);
	
	if(g_chip->txon)
	    rtx_clear_int(g_chip);

	// need to disable wls boots
		
	if(chip->txon == true && (read_buffer[4] == 0x10 ||read_buffer[4] == 0x1 || read_buffer[4] == 0x0))
		
	{		
		chip->txon = false;			
		Vout_enable(chip,0);
		
	}

	rx1619_select_charging_parameter(chip,read_buffer);

	if(chip->is_charging_mode)
	{
		chip->temp_count = 1;
		schedule_delayed_work(&chip->chg_monitor_work, msecs_to_jiffies(100));
		dev_err(chip->dev, "[rx1619] [%s] chg_monitor_work start temp_count = %d\n", __func__,chip->temp_count);
	}
	
	mutex_unlock(&chip->wireless_chg_int_lock);

	return;
}

static void rx1619_wireless_det_work(struct work_struct *work)
{
	struct rx1619_chg *chip = container_of(work, struct rx1619_chg, wireless_det_work.work);
	
	dev_err(chip->dev, "rx1619_wireless_det_work wls_det = %d   \n",gpio_get_value_cansleep(chip->wls_det_gpio));

	if(!chip->wip_psy)
			chip->wip_psy = power_supply_get_by_name("wireless");

	if(!chip->bat_psy)
			chip->bat_psy = power_supply_get_by_name("battery");
	
	if(chip->wip_psy != NULL)
		power_supply_changed(chip->wip_psy);
	if(chip->bat_psy != NULL)
		power_supply_changed(chip->bat_psy);

	return;
}

static void rx1619_fw_download_work(struct work_struct *work)
{
	struct rx1619_chg *chip = container_of(work, struct rx1619_chg, FW_download_work.work);
	union power_supply_propval pval = {0, };
	u8 boot_checksum=0xff, rx_checksum=0xff, tx_checksum=0xff, boot_version=0xff, rx_version=0xff, tx_version=0xff;
	u32 fw_rx_ver_index = 19447;
	u32 fw_tx_ver_index = 32759;
	u8 fw_rx_version;
	u8 fw_tx_version;
	bool is_need_upgrad_fw = false;
	bool is_first_bootup = false;
	bool is_err_fw_checksum = false;
	mutex_lock(&chip->wireless_fw_download_lock);
	
	fw_rx_version = ~fw_data[fw_rx_ver_index];
	fw_tx_version = ~fw_data[fw_tx_ver_index];
	
	if(!g_chip->wip_psy)
	
		g_chip->wip_psy = power_supply_get_by_name("wireless");

	if(g_chip->wip_psy == NULL)
	{
		dev_info(g_chip->dev, "wip_psy is NULL, return rx1619_fw_download_work\n");
		return;
	}
		

	power_supply_get_property(g_chip->wip_psy,POWER_SUPPLY_PROP_ONLINE, &pval);

	if(get_wls_det_gpio_val() == 1|| pval.intval == 1) //if wls online , don't download FW 
	{
		dev_info(g_chip->dev, "wip_psy is online, return rx1619_fw_download_work\n");
		return;
	}	

	dev_info(chip->dev, "fw_rx_version = 0x%02x   fw_tx_version = 0x%02x\n",fw_rx_version,fw_tx_version);

	disable_irq(gpio_to_irq(chip->wls_det_gpio));
	chip->is_fw_update = true;

retry:	
	rx1619_req_checksum_and_fw_version(g_chip, &boot_checksum, &rx_checksum, &tx_checksum, &boot_version, &rx_version, &tx_version);

	dev_info(chip->dev, "Firmware Update before!!! boot_fw=0x%02x, tx_fw=0x%02x, rx_fw=0x%02x \n",g_fw_boot_id, g_fw_tx_id, g_fw_rx_id);

	is_need_upgrad_fw = (fw_rx_version !=rx_version ||fw_tx_version != tx_version)
			&& boot_checksum == 0x66 && rx_checksum == 0x66 && tx_checksum == 0x66;
	
	is_first_bootup = (rx_version == 0 ||tx_version == 0)
			&& boot_checksum == 0 && rx_checksum == 0 && tx_checksum == 0;

	is_err_fw_checksum = boot_checksum != 0x66 || rx_checksum != 0x66 || tx_checksum != 0x66;
	
	dev_info(g_chip->dev, "is_need_upgrad_fw = %d is_first_bootup = %d is_err_fw_checksum = %d\n",is_need_upgrad_fw,is_first_bootup,is_err_fw_checksum);
	if(is_need_upgrad_fw || is_first_bootup || is_err_fw_checksum)
	{
		rx1619_onekey_download_firmware(g_chip);
		
		rx1619_req_checksum_and_fw_version(g_chip, &boot_checksum, &rx_checksum, &tx_checksum, &boot_version, &rx_version, &tx_version);
			
		if( rx_checksum == 0x66 && tx_checksum == 0x66)
		{
			dev_info(g_chip->dev, "Firmware Update Success!!! boot_fw=0x%02x, tx_fw=0x%02x, rx_fw=0x%02x \n",
						g_fw_boot_id, g_fw_tx_id, g_fw_rx_id);			
		} else {
			if(chip->fw_download_retry >= 2)
				dev_info(g_chip->dev, "Firmware Update faile!!!  retry download : %d\n",chip->fw_download_retry);
			else 
			{
				chip->fw_download_retry = chip->fw_download_retry + 1;
				dev_info(g_chip->dev, "Firmware Update faile!!! need to  retry download : %d\n",chip->fw_download_retry);
				goto retry;
			}

		}
	} else {
		dev_info(g_chip->dev, "Firmware no need to Update !! \n");
	}

	Vout_enable(chip,0);
	enable_irq(gpio_to_irq(chip->wls_det_gpio));
	chip->is_fw_update = false;
	mutex_unlock(&chip->wireless_fw_download_lock);
	return;
}

static irqreturn_t rx1619_chg_stat_handler(int irq, void *dev_id)
{
	struct rx1619_chg *chip = dev_id;

	//dev_info(chip->dev, "--------rx1619_chg_stat_handler-------\n");

	schedule_delayed_work(&chip->wireless_int_work, 0);

	return IRQ_HANDLED;
}

static irqreturn_t rx1619_chg_wls_det_handler(int irq, void *dev_id)
{
	struct rx1619_chg *chip = dev_id;

	//dev_info(chip->dev, "--------rx1619_chg_stat_handler-------\n");

	schedule_delayed_work(&chip->wireless_det_work, 0);

	return IRQ_HANDLED;
}

static void rx1619_delay_irq_enable_work(struct work_struct *work)
{
	struct rx1619_chg *chip = g_chip;
	u8 ret;

		if(chip->client->irq) {
		ret = devm_request_threaded_irq(&chip->client->dev, chip->client->irq, NULL,
				rx1619_chg_stat_handler,
				(IRQF_TRIGGER_FALLING |  IRQF_TRIGGER_RISING | IRQF_ONESHOT),
				"rx1619_chg_stat_irq", chip);
		if (ret) {
			dev_err(chip->dev, "Failed irq = %d ret = %d\n", chip->client->irq, ret);
		}
	} 
	enable_irq_wake(chip->client->irq);

		ret = devm_request_threaded_irq(&chip->client->dev,  gpio_to_irq(chip->wls_det_gpio), NULL,
				rx1619_chg_wls_det_handler,
				(IRQF_TRIGGER_FALLING |  IRQF_TRIGGER_RISING | IRQF_ONESHOT),
				"rx1619_chg_wls_det_irq", chip);
		if (ret) {
			dev_err(chip->dev, "Failed irq = %d ret = %d\n", chip->client->irq, ret);
		}
        enable_irq_wake(gpio_to_irq(chip->wls_det_gpio));

}

static int rx1619_parse_dt(struct rx1619_chg *chip)
{
	struct device_node *node = chip->dev->of_node;

	/*if (!node) {
		dev_err(chip->dev, "[rx1619] [%s] No DT data Failing Probe\n", __func__);
		return -EINVAL;
	}*/
	dev_err(chip->dev, "guzh |rx1619_parse_dt start \n");
	chip->irq_gpio = of_get_named_gpio(node, "rx,irq_gpio", 0);
	if (!gpio_is_valid(chip->irq_gpio)) {
		dev_err(chip->dev, "[rx1619] [%s] fail_irq_gpio %d\n",
						 __func__, chip->irq_gpio);
		return -EINVAL;
	}

	chip->vdd_boots_en_gpio= of_get_named_gpio(node, "VDD_BOOTS_EN-gpio", 0);

	
	chip->wl_txon_gpio= of_get_named_gpio(node, "WL_TXON-gpio", 0);

	chip->wls_det_gpio= of_get_named_gpio(node, "WLS_DET-gpio", 0);

	dev_err(chip->dev, "guzh |rx1619_parse_dt end \n");
	dev_err(chip->dev, "[rx1619] [%s] irq_gpio = %d ,vdd_boots_en_gpio = %d , wl_txon_gpio = %d\n", __func__
		,chip->irq_gpio ,chip->vdd_boots_en_gpio,chip->wl_txon_gpio);
	
	return 0;
}

static int rx1619_gpio_init(struct rx1619_chg *chip)
{
	int ret = 0;
	dev_err(chip->dev, "guzh |rx1619_gpio_init start \n");
	if (gpio_is_valid(chip->irq_gpio)) {
		gpio_direction_input(chip->irq_gpio);//colin
		chip->client->irq=gpio_to_irq(chip->irq_gpio);
		if (chip->client->irq < 0) {
			dev_err(chip->dev, "[rx1619] [%s] gpio_to_irq Fail! \n", __func__);
			goto fail_irq_gpio;
		}
	} else {
		dev_err(chip->dev, "%s: irq gpio not provided\n", __func__);
		goto fail_irq_gpio;
	}

	if (gpio_is_valid(chip->vdd_boots_en_gpio)) {
		ret = gpio_request(chip->vdd_boots_en_gpio, "vdd_boots_en");
		if (ret < 0) {
			dev_err(chip->dev, "[rx1619] [%s] vdd_boots_en gpio request Fail! \n", __func__);
			goto fail_irq_gpio;
		}
		
		gpio_direction_output(chip->vdd_boots_en_gpio, 0);
		dev_err(chip->dev, "[rx1619] [%s] vdd_boots_en gpio set to low default! \n", __func__);
	} else {
		dev_err(chip->dev, "%s: vdd_boots_en_gpio gpio not provided\n", __func__);
		goto fail_irq_gpio;
	}

	if (gpio_is_valid(chip->wl_txon_gpio)) {
		ret = gpio_request(chip->wl_txon_gpio, "vdd_boots_en");
		if (ret < 0) {
			dev_err(chip->dev, "[rx1619] [%s] wl_txon_gpio gpio request Fail! \n", __func__);
			goto fail_irq_gpio;
		}
		gpio_direction_output(chip->wl_txon_gpio, 0);
		dev_err(chip->dev, "[rx1619] [%s] wl_txon_gpio gpio set to low default! \n", __func__);
	} else {
		dev_err(chip->dev, "%s: wl_txon_gpio gpio not provided\n", __func__);
		goto fail_irq_gpio;
	}

	if (gpio_is_valid(chip->wls_det_gpio)) {
		if(gpio_to_irq(chip->wls_det_gpio) < 0)
			dev_err(chip->dev, "[rx1619] [%s] gpio_to_irq wls_det_gpio Fail! \n", __func__);
		gpio_direction_input(chip->wls_det_gpio);
		dev_err(chip->dev, "[rx1619] [%s] wls_det_gpio gpio set to low default! \n", __func__);
	} else {
		dev_err(chip->dev, "%s: wls_det_gpio gpio not provided\n", __func__);
		goto fail_irq_gpio;
	}
	
	dev_err(chip->dev, "guzh |rx1619_gpio_init end \n");
	return ret;


fail_irq_gpio:
	gpio_free(chip->irq_gpio);
	gpio_free(chip->vdd_boots_en_gpio);
	gpio_free(chip->wl_txon_gpio);
	
	return ret;
}


static ssize_t chip_cep_show(struct device *dev,
		struct device_attribute *attr,
		char *buf)
{
	u8 cep_value;
	cep_value = rx1619_get_cep_value(g_chip);
	return sprintf(buf, "rx1619 cep : 0x%x \n", cep_value);
}



static ssize_t chip_vrect_show(struct device *dev,
		struct device_attribute *attr,
		char *buf)
{
	unsigned int vrect = 0;
	vrect = rx1619_get_rx_vrect(g_chip);
	return sprintf(buf, "rx1619 Vrect : %d mV\n", vrect);
}


static ssize_t chip_vout_show(struct device *dev,
		struct device_attribute *attr,
		char *buf)
{
	unsigned int vout = 0;
	vout = rx1619_get_rx_vout(g_chip);
	return sprintf(buf, "rx1619 Vout : %d mV\n", vout);
}


static ssize_t chip_iout_show(struct device *dev,
		struct device_attribute *attr,
		char *buf)
{
	unsigned int iout = 0;
	iout = rx1619_get_rx_iout(g_chip);
	return sprintf(buf, "rx1619 Iout: %d mA\n", iout);
}


static ssize_t chip_vout_store(struct device *dev,
		struct device_attribute *attr,
		const char *buf,
		size_t count)
{
	int index;
	Vout_enable(g_chip,1);
	index = (int)simple_strtoul(buf, NULL, 10);

	if ((index < 4000) || (index > 21000)) {
		dev_err(g_chip->dev, "[rx1619] [%s] Store Voltage %s is invalid\n",
							__func__, buf);
		return count;
	} else {
		dev_info(g_chip->dev, "[rx1619] [%s] --Store output_voltage = %d\n",
							__func__, index);
		rx1619_set_vout(g_chip, index);
	}
	Vout_enable(g_chip,0);
	return count;
}


static ssize_t chip_debug_show(struct device *dev,
		struct device_attribute *attr,
		char *buf)
{
	u8 data = 0;

	//u8 boot_checksum, rx_checksum, tx_checksum, boot_version, rx_version, tx_version;
	//Vout_enable(g_chip,1);
	//rx1619_req_checksum_and_fw_version(g_chip, &boot_checksum, &rx_checksum, &tx_checksum, &boot_version, &rx_version, &tx_version);
	//dev_info(g_chip->dev, "MTP check_sum: 0x%x,0x%x,0x%x  Version:0x%x,0x%x,0x%x \n",
	//		      boot_checksum, rx_checksum, tx_checksum, boot_version, rx_version, tx_version);

	rx1619_dump_reg();
	msleep(100);
	rx1619_get_rx_vout(g_chip);
	rx1619_get_rx_vrect(g_chip);
	rx1619_get_rx_iout(g_chip);

	data = rx1619_check_i2c_is_ok(g_chip);
	//Vout_enable(g_chip,0);
	return sprintf(buf, "rx1619_check_i2c_is_ok : 0x%x \n", data);
}


static ssize_t chip_debug_store(struct device *dev,
		struct device_attribute *attr,
		const char *buf,
		size_t count)
{
	int index = 0;

	index = (int)simple_strtoul(buf, NULL, 10);

	return count;
}


static ssize_t chip_firmware_update_show(struct device *dev,
		struct device_attribute *attr,
		char *buf)
{
	bool status = false;

	dev_info(g_chip->dev, "[sp6001] [%s] Firmware Update begin\n", __func__);

	status = rx1619_onekey_download_firmware(g_chip);
	if (!status) {
		dev_err(g_chip->dev, "[rx1619] [%s] Firmware Update failed! Please try again!\n",
						__func__);
		return scnprintf(buf, PAGE_SIZE, "Firmware Update failed! Please try again! \n");

	} else {
		dev_info(g_chip->dev, "Firmware Update Success!!! boot_fw=0x%02x, tx_fw=0x%02x, rx_fw=0x%02x \n",
					g_fw_boot_id, g_fw_rx_id, g_fw_tx_id);

		dev_info(g_chip->dev, "[rx1619] [%s] Firmware Update Success!!! \n", __func__);
		return scnprintf(buf, PAGE_SIZE, "Firmware Update Success!!! boot_fw=0x%02x, tx_fw=0x%02x, rx_fw=0x%02x \n",
					g_fw_boot_id, g_fw_rx_id, g_fw_tx_id);
	}
}

static ssize_t chip_version_show(struct device *dev,
		struct device_attribute *attr,
		char *buf)
{
	
	u32 fw_rx_ver_index = 19447;
	u32 fw_tx_ver_index = 32759;
	u8 fw_rx_version;
	u8 fw_tx_version;
	
	fw_rx_version = ~fw_data[fw_rx_ver_index];
	fw_tx_version = ~fw_data[fw_tx_ver_index];
	return scnprintf(buf, PAGE_SIZE, "rx_SW=V%02x, tx_SW=V%02x,rx_fw=V%02x, tx_fw=V%02x, chip:Nu%x%x \n",
				 fw_rx_version, fw_tx_version,g_fw_rx_id, g_fw_tx_id, g_hw_id_h,g_hw_id_l);
}


static ssize_t txon_show(struct device *dev,
		struct device_attribute *attr,
		char *buf)
{

	dev_info(g_chip->dev, "txon gpio: %d\n",g_chip->txon);
	return sprintf(buf, "txon enable : %d\n", g_chip->txon );
}


static ssize_t txon_store(struct device *dev,
		struct device_attribute *attr,
		const char *buf,
		size_t count)
{
	int ret, enable;
	ret = (int)simple_strtoul(buf, NULL, 10);
	enable = !!ret;
	
	Vout_enable(g_chip,1);
	dev_info(g_chip->dev, "txon_store enable = %d\n", enable);
	if(enable)
	{		
		g_chip->txon = true;
		rx1619_start_tx_function(g_chip);
		dev_info(g_chip->dev, "rx1619_start_tx_function enable");
	}	
	else
	{
		g_chip->txon = false;
		rx1619_disable_tx_function(g_chip);
		Vout_enable(g_chip,0);
		
		dev_info(g_chip->dev, "rx1619_start_tx_function disable");
	}

	return count;
}


static DEVICE_ATTR(chip_cep, S_IWUSR | S_IRUGO, chip_cep_show, NULL);
static DEVICE_ATTR(chip_vrect, S_IWUSR | S_IRUGO, chip_vrect_show, NULL);
static DEVICE_ATTR(chip_firmware_update, S_IWUSR | S_IRUGO, chip_firmware_update_show, NULL);
static DEVICE_ATTR(chip_version, S_IWUSR | S_IRUGO, chip_version_show, NULL);
static DEVICE_ATTR(chip_vout, S_IWUSR | S_IRUGO, chip_vout_show, chip_vout_store);
static DEVICE_ATTR(chip_iout, S_IWUSR | S_IRUGO, chip_iout_show, NULL);
static DEVICE_ATTR(chip_debug, S_IWUSR | S_IRUGO, chip_debug_show, chip_debug_store);
static DEVICE_ATTR(txon, S_IWUSR | S_IRUGO, txon_show, txon_store);

static struct attribute *rx1619_sysfs_attrs[] = {
	&dev_attr_chip_cep.attr,
	&dev_attr_chip_vrect.attr,
	&dev_attr_chip_version.attr,
	&dev_attr_chip_vout.attr,
	&dev_attr_chip_iout.attr,
	&dev_attr_chip_debug.attr,
	&dev_attr_chip_firmware_update.attr,
	&dev_attr_txon.attr,
	NULL,
};

static const struct attribute_group rx1619_sysfs_group_attrs = {
	.attrs = rx1619_sysfs_attrs,
};

#if 1
static enum power_supply_property rx1619_wireless_properties[] = {
	/*
	   POWER_SUPPLY_PROP_PRESENT,
	   POWER_SUPPLY_PROP_ONLINE,
	   POWER_SUPPLY_PROP_CHARGING_ENABLED,
	   POWER_SUPPLY_PROP_RX_CHIP_ID, //RX chip id
	   POWER_SUPPLY_PROP_RX_VRECT, //RX vrect
	   POWER_SUPPLY_PROP_RX_IOUT, //RX output current
	   POWER_SUPPLY_PROP_RX_VOUT, //RX output voltage
	   POWER_SUPPLY_PROP_RX_ILIMIT, //RX Main LDO output current limit
	   POWER_SUPPLY_PROP_VOUT_SET, //Vout voltage set
	 */
	//POWER_SUPPLY_PROP_INPUT_VOLTAGE_REGULATION,
};


static int rx1619_wireless_set_property(struct power_supply *psy,
		enum power_supply_property prop,
		const union power_supply_propval *val)
{
	/*int ret;
	struct rx1619_chg *chip = power_supply_get_drvdata(psy);
	int data;*/

	switch (prop) {
		/*
		   case POWER_SUPPLY_PROP_PRESENT:
		   break;
		   case POWER_SUPPLY_PROP_CHARGING_ENABLED:
		   break;
		   case POWER_SUPPLY_PROP_VOUT_SET:
		   ret = rx1619_set_vout(chip, val->intval);
		   if(ret < 0)
		   return ret;
		   break;
		 */
	/*case POWER_SUPPLY_PROP_INPUT_VOLTAGE_REGULATION:
		data = val->intval/1000;
		data *= 2;
		ret = rx1619_set_vout(chip, data);
		break;*/
	default:
		return -EINVAL;
	}

	return 0;
}


static int rx1619_wireless_get_property(struct power_supply *psy,
		enum power_supply_property prop,
		union power_supply_propval *val)
{
	/*int tmp;
	struct rx1619_chg *chip = power_supply_get_drvdata(psy);*/

	switch (prop) {
		/*
		   case POWER_SUPPLY_PROP_PRESENT:
		   break;
		   case POWER_SUPPLY_PROP_ONLINE:
		   break;
		   case POWER_SUPPLY_PROP_CHARGING_ENABLED:
		   break;
		   case POWER_SUPPLY_PROP_RX_CHIP_ID:
		   break;
		   case POWER_SUPPLY_PROP_RX_VRECT:
		   val->intval = rx1619_get_rx_vrect(chip);
		   break;
		   case POWER_SUPPLY_PROP_RX_IOUT:
		   val->intval = rx1619_get_rx_iout(chip);
		   break;
		   case POWER_SUPPLY_PROP_RX_VOUT:
		   val->intval = rx1619_get_rx_vout(chip);
		   break;
		   case POWER_SUPPLY_PROP_VOUT_SET:
		   val->intval = 0;
		   break;
		 */
	/*case POWER_SUPPLY_PROP_INPUT_VOLTAGE_REGULATION:
		tmp = rx1619_get_rx_vout(chip);
		val->intval = tmp/2;
		break;*/
	default:
		return -EINVAL;
	}
	return 0;
}  
#endif


// first step: define regmap_config
static const struct regmap_config rx1619_regmap_config = {
	.reg_bits = 16,
	.val_bits = 8,
	.max_register = 0xFFFF,
};

static int rx1619_prop_is_writeable(struct power_supply *psy,
		enum power_supply_property psp)
{
	int rc;

	switch (psp) {
	/*case POWER_SUPPLY_PROP_INPUT_VOLTAGE_REGULATION:
		return 1;*/
	default:
		rc = 0;
		break;
	}

	return rc;
}

static int rx1619_probe(struct i2c_client *client,const struct i2c_device_id *id)
{
	int ret = 0;
	struct rx1619_chg *chip;
	//struct kobject *rx1619_kobj;

	struct power_supply_config wip_psy_cfg = {};
	chip = devm_kzalloc(&client->dev, sizeof(*chip), GFP_KERNEL);
	if (!chip) {
		dev_err(&client->dev, "i2c allocated device info data failed!\n");
		return -ENOMEM;
	}

	dev_err(chip->dev, "guzh |rx1619_probe start \n");
	chip->regmap = devm_regmap_init_i2c(client, &rx1619_regmap_config);
	if (!chip->regmap) {
		dev_err(&client->dev, "parent regmap is missing\n");
		return -EINVAL;
	}

	chip->client = client;
	chip->dev = &client->dev;

	device_init_wakeup(&client->dev, true);
	i2c_set_clientdata(client, chip);
	
	rx1619_parse_dt(chip);
	rx1619_gpio_init(chip);

	mutex_init(&chip->wireless_chg_lock);
	mutex_init(&chip->wireless_chg_int_lock);
	mutex_init(&chip->wireless_fw_download_lock);
	mutex_init(&chip->i2c_rw_lock);
	INIT_DELAYED_WORK(&chip->wireless_int_work, rx1619_wireless_int_work);

	INIT_DELAYED_WORK(&chip->chg_monitor_work, rx_monitor_work);

	INIT_DELAYED_WORK(&chip->FW_download_work, rx1619_fw_download_work);

	INIT_DELAYED_WORK(&chip->delay_irq_enable_work, rx1619_delay_irq_enable_work);

	INIT_DELAYED_WORK(&chip->wireless_det_work, rx1619_wireless_det_work);

	chip->wip_psy_d.name                    = "rx1619";
	chip->wip_psy_d.type                    = POWER_SUPPLY_TYPE_WIRELESS;
	chip->wip_psy_d.get_property            = rx1619_wireless_get_property;
	chip->wip_psy_d.set_property            = rx1619_wireless_set_property;
	chip->wip_psy_d.properties            = rx1619_wireless_properties;
	chip->wip_psy_d.num_properties        = ARRAY_SIZE(rx1619_wireless_properties);
	chip->wip_psy_d.property_is_writeable = rx1619_prop_is_writeable,

	wip_psy_cfg.drv_data = chip;

	chip->is_fw_update = false;

	chip->wip_psy = devm_power_supply_register(chip->dev, &chip->wip_psy_d, &wip_psy_cfg);
	if (IS_ERR(chip->wip_psy)) {
		dev_err(chip->dev, "Couldn't register wip psy rc=%ld\n", PTR_ERR(chip->wip_psy));
		//return ret;
  		chip->wip_psy = power_supply_get_by_name("wireless");
		if(!!chip->wip_psy)
			dev_err(chip->dev, "power_supply_get_by_name wireless success");
	}
	
/*
	rx1619_kobj = kobject_create_and_add("rx1619", NULL);
	if (!rx1619_kobj) {
		dev_err(chip->dev, "sysfs_create_group fail");
		goto error_sysfs;
	}*/
	ret = sysfs_create_group(&chip->client->dev.kobj,&rx1619_sysfs_group_attrs);
	if (ret < 0)
	{
		dev_err(chip->dev, "sysfs_create_group fail %d\n", ret);
		goto error_sysfs;
	}

	chip->fw_download_retry = 0;
	g_chip = chip;
	schedule_delayed_work(&chip->FW_download_work, msecs_to_jiffies(40*1000));

	schedule_delayed_work(&chip->delay_irq_enable_work, msecs_to_jiffies(10*1000));
	dev_err(chip->dev, "[rx1619 guzh] [%s] success! \n", __func__);
	dev_err(chip->dev, "guzh |rx1619_probe end \n ");
	return 0;


error_sysfs:
	sysfs_remove_group(&chip->client->dev.kobj, &rx1619_sysfs_group_attrs);
	dev_err(chip->dev, "[rx1619] [%s] rx1619 probe error_sysfs! \n", __func__);

	mutex_destroy(&chip->wireless_chg_lock);
	mutex_destroy(&chip->wireless_chg_int_lock);
	mutex_destroy(&chip->wireless_fw_download_lock);
	mutex_destroy(&chip->i2c_rw_lock);

	if (chip->irq_gpio > 0)
		gpio_free(chip->irq_gpio);

	return 0;
}

static int rx1619_remove(struct i2c_client *client)
{
	struct rx1619_chg *chip = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&chip->chg_monitor_work);
	cancel_delayed_work_sync(&chip->wireless_int_work);
	cancel_delayed_work_sync(&chip->FW_download_work);

	return 0;
}

static const struct i2c_device_id rx1619_id[] = {
	{rx1619_DRIVER_NAME, 0},
	{},
};
MODULE_DEVICE_TABLE(i2c, rx1619_id);

static struct of_device_id  rx1619_match_table[] = {
	{ .compatible = "nuvolta,wl_charger_rx1619",},
	{}
};

static struct i2c_driver rx1619_driver = {
	.driver = {
		.name = rx1619_DRIVER_NAME,
		.of_match_table = rx1619_match_table,
	},
	.probe = rx1619_probe,
	.remove = rx1619_remove,
	.id_table = rx1619_id,
};

static int __init rx1619_init(void)
{
	int ret;

	ret = i2c_add_driver(&rx1619_driver);
	if (ret)
		printk(KERN_ERR "rx1619 i2c driver init failed!\n");

	return ret;
}

static void __exit rx1619_exit(void)
{
	i2c_del_driver(&rx1619_driver);
}

module_init(rx1619_init);
module_exit(rx1619_exit);

MODULE_AUTHOR("colin");
MODULE_DESCRIPTION("NUVOLTA Wireless Power Charger Monitor driver");
MODULE_LICENSE("GPL v2");

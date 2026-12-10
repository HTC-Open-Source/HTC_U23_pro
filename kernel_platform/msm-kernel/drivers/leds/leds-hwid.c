
/* Copyright (c) 2013, The Linux Foundation. All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 and
 * only version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include <linux/err.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/kernel.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/slab.h>
#include <linux/of_gpio.h>


#define LED_GPIO_LED_LIGHT_DRIVER_NAME	"qcom,leds-gpio-ledlight"
#define LED_TRIGGER_DEFAULT		"none"

struct led_gpio_led_light_data {
	int led1_light;
	int led2_light;
	u32 led1_light_flag;
	u32 led2_light_flag;
	int brightness;
	struct led_classdev cdev;

};

static struct led_gpio_led_light_data *led_light1 = NULL; 
static struct led_gpio_led_light_data *led_light2 = NULL;
static char * led1_lightname = "led1";
static char * led2_lightname = "led2";



static struct of_device_id led_gpio_led_light_of_match[] = {
	{.compatible = LED_GPIO_LED_LIGHT_DRIVER_NAME,},
	{},
};

static void led_gpio_brightness_set1(struct led_classdev *led_cdev,
				    enum led_brightness value)
{
	int rc = 0;
	struct led_gpio_led_light_data *led_light1=
	    container_of(led_cdev, struct led_gpio_led_light_data, cdev);

	int brightness = (int)value;

	int temp = (brightness > 0) ? 1 : 0;
	
	rc = gpio_direction_output(led_light1->led1_light, temp);
	if (rc) {
		pr_err("%s: Failed to set gpio %d\n", __func__,
			   led_light1->led1_light);
		goto err;
	}
	


	led_light1->brightness = brightness;
err:
	return;
}

static void led_gpio_brightness_set2(struct led_classdev *led_cdev,
				    enum led_brightness value)
{
	int rc = 0;

	struct led_gpio_led_light_data *led_light2=
	    container_of(led_cdev, struct led_gpio_led_light_data, cdev);

	int brightness = (int)value;
	

	int temp = (brightness > 0) ? 1 : 0;
	
	rc = gpio_direction_output(led_light2->led2_light, temp);
	if (rc) {
		pr_err("%s: Failed to set gpio %d\n", __func__,
			   led_light2->led2_light);
		goto err;
	}
	


	led_light2->brightness = brightness;
err:
	return;
}

static enum led_brightness led_gpio_brightness_get1(struct led_classdev
						   *led_cdev)
{
	struct led_gpio_led_light_data *led_light1=
	    container_of(led_cdev, struct led_gpio_led_light_data, cdev);
		led_light1->brightness = gpio_get_value_cansleep(led_light1->led1_light);
	return led_light1->brightness;
}

static enum led_brightness led_gpio_brightness_get2(struct led_classdev
						   *led_cdev)
{
	struct led_gpio_led_light_data *led_light2=
	    container_of(led_cdev, struct led_gpio_led_light_data, cdev);
		led_light2->brightness = gpio_get_value_cansleep(led_light2->led2_light);	
	
	return led_light2->brightness;
}

int  led_gpio_led_light_probe(struct platform_device *pdev)
{
	int rc = 0;
	const char *temp_str;
	struct device_node *node = pdev->dev.of_node;

	led_light1 = devm_kzalloc(&pdev->dev, sizeof(struct led_gpio_led_light_data),
				 GFP_KERNEL);
	if (led_light1 == NULL) {
		dev_err(&pdev->dev, "%s:%d Unable to allocate memory\n",
			__func__, __LINE__);
		return -ENOMEM;
	}
	led_light2 = devm_kzalloc(&pdev->dev, sizeof(struct led_gpio_led_light_data),
				 GFP_KERNEL);
	if (led_light2 == NULL) {
		dev_err(&pdev->dev, "%s:%d Unable to allocate memory\n",
			__func__, __LINE__);
		return -ENOMEM;
	}

	
	led_light1->cdev.default_trigger = LED_TRIGGER_DEFAULT;
	led_light2->cdev.default_trigger = LED_TRIGGER_DEFAULT;
	rc = of_property_read_string(node, "linux,default-trigger", &temp_str);
	if (!rc)
		{
		led_light1->cdev.default_trigger = temp_str;
		led_light2->cdev.default_trigger = temp_str;
		}
		

	led_light1->led1_light = of_get_named_gpio_flags(node, "qcom,led1_light", 0,&led_light1->led1_light_flag);
	led_light2->led1_light = of_get_named_gpio_flags(node, "qcom,led1_light", 0,&led_light2->led1_light_flag);

	if (led_light1->led1_light < 0) {
		dev_err(&pdev->dev,
			"Looking up %s property in node %s failed. rc =  %d\n",
			"led1_light", node->full_name, led_light1->led1_light);
		goto error;
	} else {
		rc = gpio_request(led_light1->led1_light, "led1_light");
		if (rc) {
			dev_err(&pdev->dev,
				"%s: Failed to request gpio %d,rc = %d\n",
				__func__, led_light1->led1_light, rc);

			goto error;
		}
	}
 
	led_light1->led2_light = of_get_named_gpio_flags(node, "qcom,led2_light", 0, &led_light1->led2_light_flag);
	led_light2->led2_light = of_get_named_gpio_flags(node, "qcom,led2_light", 0, &led_light2->led2_light_flag);

	if (led_light1->led2_light < 0) {
		dev_err(&pdev->dev,
			"Looking up %s property in node %s failed. rc =  %d\n",
			"led2_light", node->full_name, led_light2->led2_light);
		goto error;
	} else {
		rc = gpio_request(led_light2->led2_light, "led2_light");
		if (rc) {
			dev_err(&pdev->dev,
				"%s: Failed to request gpio %d,rc = %d\n",
				__func__, led_light1->led2_light, rc);

			goto error;
		}
	}

 	gpio_direction_input(led_light1->led1_light);
	gpio_direction_input(led_light2->led2_light);

	

	led_light1->cdev.name = led1_lightname;
	led_light2->cdev.name = led2_lightname;
	

	
	platform_set_drvdata(pdev, led_light1);
	led_light1->cdev.brightness = LED_OFF;
	led_light1->cdev.max_brightness = LED_FULL;
	led_light1->cdev.brightness_set = led_gpio_brightness_set1;
	gpio_direction_input(led_light1->led1_light);
	gpio_direction_input(led_light2->led2_light);
	led_light1->cdev.brightness_get = led_gpio_brightness_get1;
	
	platform_set_drvdata(pdev, led_light2);
	led_light2->cdev.brightness = LED_OFF;
	led_light2->cdev.max_brightness = LED_FULL;
	led_light2->cdev.brightness_set = led_gpio_brightness_set2;
	gpio_direction_input(led_light1->led1_light);
	gpio_direction_input(led_light2->led2_light);
	led_light2->cdev.brightness_get = led_gpio_brightness_get2;
	
	rc = led_classdev_register(&pdev->dev, &led_light1->cdev);
	if (rc) {
		dev_err(&pdev->dev, "%s: Failed to register led dev. rc = %d\n",
			__func__, rc);
		goto error;
	}
	rc = led_classdev_register(&pdev->dev, &led_light2->cdev);
	if (rc) {
		dev_err(&pdev->dev, "%s: Failed to register led dev. rc = %d\n",
			__func__, rc);
		goto error;
	}
	
	return 0;

error:
	devm_kfree(&pdev->dev, led_light1);
	
	devm_kfree(&pdev->dev, led_light2);
	return rc;
}

int  led_gpio_led_light1_remove(struct platform_device *pdev)
{
	struct led_gpio_led_light_data *led_light1 =
	    (struct led_gpio_led_light_data *)platform_get_drvdata(pdev);

	led_classdev_unregister(&led_light1->cdev);
	devm_kfree(&pdev->dev, led_light1);
	

	return 0;
}

int  led_gpio_led_light2_remove(struct platform_device *pdev)
{
	struct led_gpio_led_light_data *led_light2 =
	    (struct led_gpio_led_light_data *)platform_get_drvdata(pdev);

	led_classdev_unregister(&led_light2->cdev);
	devm_kfree(&pdev->dev, led_light2);
	

	return 0;
}

static struct platform_driver led_gpio_led_light_driver = {
	.probe = led_gpio_led_light_probe,
	.remove = led_gpio_led_light1_remove,
	.remove = led_gpio_led_light2_remove,
	.driver = {
		   .name = LED_GPIO_LED_LIGHT_DRIVER_NAME,
		   .of_match_table = led_gpio_led_light_of_match,
		   }
};

module_platform_driver(led_gpio_led_light_driver);

MODULE_AUTHOR("Raphael Assenat <raph@8d.com>, Trent Piepho <tpiepho@freescale.com>");

MODULE_DESCRIPTION("GPIO LED driver");
MODULE_LICENSE("GPL");
MODULE_ALIAS("platform:leds-hwid-gpio");

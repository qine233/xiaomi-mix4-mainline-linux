// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal mainline input-ff driver for Awinic AW8697 LRA haptic driver
 * (Xiaomi MIX 4 / odin).
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#define AW8697_REG_ID		0x00
#define AW8697_REG_SYSST	0x01
#define AW8697_REG_SYSINT	0x02
#define AW8697_REG_SYSINTM	0x03
#define AW8697_REG_SYSCTRL	0x04
#define AW8697_REG_GO		0x05
#define AW8697_REG_CONT_CTRL	0x48
#define AW8697_REG_F_PRE_H	0x49
#define AW8697_REG_F_PRE_L	0x4a
#define AW8697_REG_TD_H		0x4b
#define AW8697_REG_TD_L		0x4c
#define AW8697_REG_TSET		0x4d
#define AW8697_REG_DRV_LVL	0x55
#define AW8697_REG_DRV_LVL_OV	0x56
#define AW8697_REG_BEMF_NUM	0x5a
#define AW8697_REG_DATDBG	0x5b
#define AW8697_REG_BSTDBG1	0x5c
#define AW8697_REG_BSTDBG2	0x5d
#define AW8697_REG_BSTDBG3	0x5e
#define AW8697_REG_DBGCTRL	0x60
#define AW8697_REG_PROC_CTRL	0x61
#define AW8697_REG_GLB_STATE	0x0f

#define AW8697_CHIPID		0x97

#define AW8697_SYSCTRL_PLAY_MODE_MASK	GENMASK(3, 2)
#define AW8697_SYSCTRL_PLAY_MODE_CONT	0x08
#define AW8697_SYSCTRL_WORK_MODE_MASK	GENMASK(1, 0)
#define AW8697_SYSCTRL_WORK_ACTIVE	0x00
#define AW8697_SYSCTRL_WORK_STANDBY	0x01
#define AW8697_SYSCTRL_BST_MODE_MASK	BIT(4)
#define AW8697_SYSCTRL_BST_MODE_BYPASS	0x00

#define AW8697_CONT_CTRL_EN_CLOSE	BIT(3)
#define AW8697_CONT_CTRL_F0_DETECT_DIS	0x00
#define AW8697_CONT_CTRL_O2C_DIS	0x00
#define AW8697_CONT_CTRL_AUTO_BRK_EN	BIT(0)

struct aw8697_data {
	struct i2c_client *client;
	struct regmap *regmap;
	struct input_dev *input;
	struct gpio_desc *reset_gpio;
	struct work_struct play_work;
	u16 magnitude;
	bool running;
};

static const struct regmap_config aw8697_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0x7f,
};

static int aw8697_stop(struct aw8697_data *hap)
{
	int ret;

	ret = regmap_write(hap->regmap, AW8697_REG_GO, 0x00);
	if (ret)
		return ret;

	return regmap_update_bits(hap->regmap, AW8697_REG_SYSCTRL,
				  AW8697_SYSCTRL_WORK_MODE_MASK,
				  AW8697_SYSCTRL_WORK_STANDBY);
}

static int aw8697_start_cont(struct aw8697_data *hap, u16 magnitude)
{
	u8 drv_lvl;
	int ret;

	/* Map 1..65535 to conservative 0x18..0x49 (stock vib_cont_drv_lev = 0x49) */
	drv_lvl = 0x18 + (((u32)magnitude * (0x49 - 0x18)) >> 16);

	ret = aw8697_stop(hap);
	if (ret)
		return ret;

	ret = regmap_update_bits(hap->regmap, AW8697_REG_SYSCTRL,
				 AW8697_SYSCTRL_PLAY_MODE_MASK |
				 AW8697_SYSCTRL_WORK_MODE_MASK,
				 AW8697_SYSCTRL_PLAY_MODE_CONT |
				 AW8697_SYSCTRL_WORK_ACTIVE);
	if (ret)
		return ret;

	/* Open-loop CONT mode with stock odin F0=170Hz (0x6a4) */
	ret = regmap_write(hap->regmap, AW8697_REG_CONT_CTRL,
			   AW8697_CONT_CTRL_AUTO_BRK_EN);
	if (ret)
		return ret;

	ret = regmap_write(hap->regmap, AW8697_REG_F_PRE_H, 0x06);
	if (ret)
		return ret;
	ret = regmap_write(hap->regmap, AW8697_REG_F_PRE_L, 0xa4);
	if (ret)
		return ret;

	ret = regmap_write(hap->regmap, AW8697_REG_DRV_LVL, drv_lvl);
	if (ret)
		return ret;
	ret = regmap_write(hap->regmap, AW8697_REG_DRV_LVL_OV, drv_lvl);
	if (ret)
		return ret;

	return regmap_write(hap->regmap, AW8697_REG_GO, 0x01);
}

static void aw8697_play_work(struct work_struct *work)
{
	struct aw8697_data *hap = container_of(work, struct aw8697_data, play_work);

	if (hap->running && hap->magnitude)
		aw8697_start_cont(hap, hap->magnitude);
	else
		aw8697_stop(hap);
}

static int aw8697_haptics_play(struct input_dev *dev, void *data,
			       struct ff_effect *effect)
{
	struct aw8697_data *hap = input_get_drvdata(dev);
	u16 mag = max(effect->u.rumble.strong_magnitude,
		      effect->u.rumble.weak_magnitude);

	hap->magnitude = mag;
	hap->running = mag > 0;
	schedule_work(&hap->play_work);
	return 0;
}

static void aw8697_close(struct input_dev *input)
{
	struct aw8697_data *hap = input_get_drvdata(input);

	cancel_work_sync(&hap->play_work);
	aw8697_stop(hap);
}

static int aw8697_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct aw8697_data *hap;
	unsigned int chipid = 0;
	int ret;

	hap = devm_kzalloc(dev, sizeof(*hap), GFP_KERNEL);
	if (!hap)
		return -ENOMEM;

	hap->client = client;
	INIT_WORK(&hap->play_work, aw8697_play_work);

	hap->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(hap->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(hap->reset_gpio),
				     "failed to get reset gpio\n");

	if (hap->reset_gpio) {
		gpiod_set_value_cansleep(hap->reset_gpio, 0);
		usleep_range(1000, 2000);
		gpiod_set_value_cansleep(hap->reset_gpio, 1);
		usleep_range(3500, 4500);
	}

	hap->regmap = devm_regmap_init_i2c(client, &aw8697_regmap_config);
	if (IS_ERR(hap->regmap))
		return PTR_ERR(hap->regmap);

	ret = regmap_read(hap->regmap, AW8697_REG_ID, &chipid);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read chip id\n");

	if (chipid != AW8697_CHIPID) {
		dev_err(dev, "unexpected chip id: 0x%02x\n", chipid);
		return -ENODEV;
	}

	/* Soft reset and mask interrupts */
	regmap_write(hap->regmap, AW8697_REG_ID, 0xaa);
	usleep_range(2000, 3000);
	regmap_write(hap->regmap, AW8697_REG_SYSINTM, 0xff);
	aw8697_stop(hap);

	hap->input = devm_input_allocate_device(dev);
	if (!hap->input)
		return -ENOMEM;

	hap->input->name = "aw8697-haptics";
	hap->input->id.bustype = BUS_I2C;
	hap->input->close = aw8697_close;
	input_set_drvdata(hap->input, hap);
	input_set_capability(hap->input, EV_FF, FF_RUMBLE);

	ret = input_ff_create_memless(hap->input, NULL, aw8697_haptics_play);
	if (ret)
		return ret;

	ret = input_register_device(hap->input);
	if (ret)
		return ret;

	dev_info(dev, "AW8697 haptics registered (chipid=0x%02x)\n", chipid);
	return 0;
}

static const struct of_device_id aw8697_of_match[] = {
	{ .compatible = "awinic,aw8697" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, aw8697_of_match);

static struct i2c_driver aw8697_driver = {
	.driver = {
		.name = "aw8697-haptics",
		.of_match_table = aw8697_of_match,
	},
	.probe = aw8697_probe,
};
module_i2c_driver(aw8697_driver);

MODULE_DESCRIPTION("Awinic AW8697 Haptic Driver");
MODULE_LICENSE("GPL");

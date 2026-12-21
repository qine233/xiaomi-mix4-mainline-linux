// SPDX-License-Identifier: GPL-2.0
/*
 * FocalTech FTM5 (SALIXP) SPI touchscreen driver for Xiaomi MIX 4 (odin).
 *
 * The controller is wired to QUPv3 SE11 (spi@a8c000) with a reset line on
 * GPIO 22 and an active-low interrupt line on GPIO 23.  Some register
 * writes/reads use the vendor framing:
 *
 *   write: opcode (0xFA), 32-bit big-endian register address, data...
 *   read:  opcode (0xFB) + 32-bit big-endian register address with CS held,
 *          then a receive phase whose first byte is a dummy byte.
 *
 * Events are fetched from the FIFO with the 0x87 opcode (no address), again
 * followed by a receive phase that starts with a dummy byte.  Reads are
 * driven by the active-low interrupt on GPIO 23 through a threaded IRQ
 * handler; while a finger is down an 8 ms delayed work keeps polling as a
 * fallback, so the bus is idle when nobody is touching the panel.
 */

#include <linux/delay.h>
#include <linux/err.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/spi/spi.h>
#include <linux/workqueue.h>

#define FTS_CMD_HW_REG_W		0xFA
#define FTS_CMD_HW_REG_R		0xFB
#define FTS_CMD_FIFO_READALL		0x87
#define FTS_CMD_SCAN_MODE		0xA0

#define FTS_REG_CHIP_ID			0x20000000
#define FTS_REG_FW_VER			0x20000004
#define FTS_REG_ICR			0x2000002D
#define FTS_REG_GPIO_DIR		0x20000032
#define FTS_REG_GPIO_PULLUP		0x20000034
#define FTS_REG_GPIO_CFG0		0x2000003D
#define FTS_REG_GPIO_CFG3		0x2000003E

#define FTS_CHIP_ID0			0x36
#define FTS_CHIP_ID1			0x40

#define FTS_GPIO_DIR_SPI4_VALUE		0x10
#define FTS_GPIO_PULLUP_SPI4_VALUE	0x02
#define FTS_GPIO_CFG3_SALIXP		0x07
#define FTS_GPIO_CFG0_SALIXP		0x30
#define FTS_SPI4_MASK			0x02

#define FTS_SCAN_MODE_ACTIVE		0x00
#define FTS_SCAN_ENABLE_SENSING		0x01
#define FTS_SCAN_DISABLE_SENSING	0x00

#define FTS_EVT_NOEVENT			0x00
#define FTS_EVT_CONTROLLER_READY	0x03
#define FTS_EVT_ENTER_POINT		0x10
#define FTS_EVT_MOTION_POINT		0x20
#define FTS_EVT_LEAVE_POINT		0x30

#define FTS_TOUCH_FINGER		0x01

#define FTS_EVENT_SIZE			8
#define FTS_FIFO_DEPTH			32
#define FTS_MAX_TOUCHES			10

/*
 * Keep every SPI transfer well under the SE11 FIFO size so the GENI driver
 * always uses its FIFO path (matching the vendor/Windows FIFO-only setup).
 * 4 events per batch means the largest read is 3 * 8 + 1 = 25 bytes.
 */
#define FTS_MAX_READ_EVENTS		4
#define FTS_MAX_READ_BYTES		(FTS_EVENT_SIZE * FTS_MAX_READ_EVENTS)

#define FTS_AXIS_X_MAX			10800
#define FTS_AXIS_Y_MAX			24000
#define ODIN_FTS_X_MAX			1079
#define ODIN_FTS_Y_MAX			2399

#define FTS_POLL_INTERVAL_MS		8
#define FTS_RETRY_INTERVAL_MS		500
#define FTS_MAX_BATCHES			8

struct odin_fts {
	struct spi_device *spi;
	struct input_dev *input;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *irq_gpio;
	struct regulator *vdd;
	struct regulator *avdd;
	struct mutex lock;
	struct delayed_work poll_work;
	int irq;
	bool irq_enabled;
	bool down[FTS_MAX_TOUCHES];
	bool any_down;
	bool ready;
	bool stopping;
	unsigned int error_count;
};

static int odin_fts_write(struct odin_fts *ts, const u8 *buf, size_t len)
{
	struct spi_transfer xfer = {
		.tx_buf = buf,
		.len = len,
	};
	struct spi_message msg;

	spi_message_init(&msg);
	spi_message_add_tail(&xfer, &msg);

	return spi_sync(ts->spi, &msg);
}

static int odin_fts_write_hw_reg(struct odin_fts *ts, u32 addr,
				 const u8 *data, size_t len)
{
	u8 cmd[5 + 64];
	size_t i;

	if (len > sizeof(cmd) - 5)
		return -EINVAL;

	cmd[0] = FTS_CMD_HW_REG_W;
	cmd[1] = addr >> 24;
	cmd[2] = addr >> 16;
	cmd[3] = addr >> 8;
	cmd[4] = addr;
	for (i = 0; i < len; i++)
		cmd[5 + i] = data[i];

	return odin_fts_write(ts, cmd, 5 + len);
}

/*
 * Read phase framing: send the command header while keeping CS asserted,
 * then clock in len + 1 bytes (the first byte is a dummy).  The two
 * transfers live in one spi_message so the SPI core holds CS across both;
 * spi-geni-qcom programs FRAGMENTATION for the non-final transfer.
 */
static int odin_fts_read_framed(struct odin_fts *ts, u8 opcode, u32 addr,
				unsigned int addr_size, u8 *out, size_t len)
{
	struct spi_transfer xfers[2] = {};
	struct spi_message msg;
	u8 cmd[5];
	u8 rx[FTS_MAX_READ_BYTES + 1];
	size_t hdr = 1 + addr_size;
	unsigned int i;
	int ret;

	if (!len || len > FTS_MAX_READ_BYTES)
		return -EINVAL;

	cmd[0] = opcode;
	for (i = 0; i < addr_size; i++)
		cmd[1 + i] = addr >> ((addr_size - 1 - i) * 8);

	xfers[0].tx_buf = cmd;
	xfers[0].len = hdr;
	xfers[0].cs_change = 0;

	xfers[1].rx_buf = rx;
	xfers[1].len = len + 1;
	xfers[1].cs_change = 0;

	spi_message_init(&msg);
	spi_message_add_tail(&xfers[0], &msg);
	spi_message_add_tail(&xfers[1], &msg);

	ret = spi_sync(ts->spi, &msg);
	if (ret)
		return ret;

	memcpy(out, rx + 1, len);
	return 0;
}

static int odin_fts_read_hw_reg(struct odin_fts *ts, u32 addr, u8 *out,
				size_t len)
{
	return odin_fts_read_framed(ts, FTS_CMD_HW_REG_R, addr, 4, out, len);
}

static int odin_fts_fifo_read_events(struct odin_fts *ts, u8 *events,
				     unsigned int max_events,
				     unsigned int *remaining)
{
	u8 first[FTS_EVENT_SIZE];
	u8 more[FTS_EVENT_SIZE * FTS_MAX_READ_EVENTS];
	unsigned int count, total, want;
	int ret;

	if (!max_events || max_events > FTS_MAX_READ_EVENTS)
		max_events = FTS_MAX_READ_EVENTS;

	ret = odin_fts_read_framed(ts, FTS_CMD_FIFO_READALL, 0, 0,
				   first, sizeof(first));
	if (ret)
		return ret;

	memcpy(events, first, sizeof(first));
	count = first[7] & 0x1F;
	if (remaining)
		*remaining = count;

	if (count > FTS_FIFO_DEPTH - 1)
		count = FTS_FIFO_DEPTH - 1;
	if (count > max_events - 1)
		count = max_events - 1;

	total = 1;
	if (count) {
		want = count * FTS_EVENT_SIZE;
		ret = odin_fts_read_framed(ts, FTS_CMD_FIFO_READALL, 0, 0,
					   more, want);
		if (ret)
			return ret;
		memcpy(events + FTS_EVENT_SIZE, more, want);
		total += count;
	}

	return total;
}

static int odin_fts_scan_mode_set(struct odin_fts *ts, u8 mode, u8 settings)
{
	u8 cmd[3] = { FTS_CMD_SCAN_MODE, mode, settings };
	size_t len = (mode == 0x01) ? 2 : 3;

	return odin_fts_write(ts, cmd, len);
}

static int odin_fts_spi4_mode_set(struct odin_fts *ts)
{
	static const struct {
		u32 reg;
		u8 value;
	} seq[] = {
		{ FTS_REG_GPIO_DIR,    FTS_GPIO_DIR_SPI4_VALUE },
		{ FTS_REG_GPIO_PULLUP, FTS_GPIO_PULLUP_SPI4_VALUE },
		{ FTS_REG_GPIO_CFG3,   FTS_GPIO_CFG3_SALIXP },
		{ FTS_REG_GPIO_CFG0,   FTS_GPIO_CFG0_SALIXP },
		{ FTS_REG_ICR,         FTS_SPI4_MASK },
	};
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(seq); i++) {
		ret = odin_fts_write_hw_reg(ts, seq[i].reg, &seq[i].value, 1);
		if (ret)
			return ret;
	}
	msleep(1);
	return 0;
}

static int odin_fts_wait_controller_ready(struct odin_fts *ts)
{
	u8 events[FTS_EVENT_SIZE];
	unsigned int remaining;
	int attempt, elapsed;

	/* Matches the vendor pollForEvent(): 3 x 100 ms attempts. */
	for (attempt = 0; attempt < 3; attempt++) {
		for (elapsed = 0; elapsed < 100; elapsed++) {
			int count;

			count = odin_fts_fifo_read_events(ts, events, 1,
							  &remaining);
			if (count < 0)
				return count;
			if (count >= 1 && events[0] == FTS_EVT_CONTROLLER_READY)
				return 0;
			msleep(1);
		}
	}
	return -ETIMEDOUT;
}

static int odin_fts_bringup(struct odin_fts *ts)
{
	struct device *dev = &ts->spi->dev;
	u8 id[2] = { 0, 0 };
	u8 fw[2] = { 0, 0 };
	int ret, i;

	ts->ready = false;

	gpiod_set_value_cansleep(ts->reset_gpio, 1);
	msleep(10);
	gpiod_set_value_cansleep(ts->reset_gpio, 0);
	msleep(30);

	ret = odin_fts_wait_controller_ready(ts);
	if (ret)
		dev_dbg(dev, "controller ready: %d\n", ret);

	ret = odin_fts_spi4_mode_set(ts);
	if (ret) {
		dev_err(dev, "SPI4 mode set failed: %d\n", ret);
		return ret;
	}
	msleep(10);

	ret = -ENODEV;
	for (i = 0; i < 3; i++) {
		ret = odin_fts_read_hw_reg(ts, FTS_REG_CHIP_ID, id,
					   sizeof(id));
		if (!ret && id[0] == FTS_CHIP_ID0 && id[1] == FTS_CHIP_ID1)
			break;
		msleep(10);
	}

	if (ret || id[0] != FTS_CHIP_ID0 || id[1] != FTS_CHIP_ID1) {
		dev_err(dev, "chip id mismatch: %02x %02x (ret=%d)\n",
			id[0], id[1], ret);
		return -ENODEV;
	}
	dev_info(dev, "chip id %02x %02x\n", id[0], id[1]);

	ret = odin_fts_read_hw_reg(ts, FTS_REG_FW_VER, fw, sizeof(fw));
	dev_info(dev, "fw ver %02x %02x (ret=%d)\n", fw[0], fw[1], ret);

	ret = odin_fts_scan_mode_set(ts, FTS_SCAN_MODE_ACTIVE,
				     FTS_SCAN_ENABLE_SENSING);
	if (ret) {
		dev_err(dev, "scan mode enable failed: %d\n", ret);
		return ret;
	}

	ts->ready = true;
	ts->error_count = 0;
	return 0;
}

static int odin_fts_input_init(struct odin_fts *ts)
{
	struct input_dev *input;
	int ret;

	input = devm_input_allocate_device(&ts->spi->dev);
	if (!input)
		return -ENOMEM;

	ts->input = input;
	input->name = "Odin FTS SPI Touchscreen";
	input->id.bustype = BUS_SPI;
	input->id.vendor = 0x2717;
	input->id.product = 0x0001;
	input->id.version = 0x0100;

	input_set_abs_params(input, ABS_MT_POSITION_X, 0, ODIN_FTS_X_MAX, 0, 0);
	input_set_abs_params(input, ABS_MT_POSITION_Y, 0, ODIN_FTS_Y_MAX, 0, 0);

	ret = input_mt_init_slots(input, FTS_MAX_TOUCHES, INPUT_MT_DIRECT);
	if (ret)
		return ret;

	input_set_capability(input, EV_KEY, BTN_TOUCH);

	return input_register_device(input);
}

static bool odin_fts_process_events(struct odin_fts *ts, const u8 *raw,
				    unsigned int count)
{
	unsigned int i, j;
	bool dirty = false;
	bool any_down = false;
	bool reinit = false;

	for (i = 0; i < count; i++) {
		const u8 *ev = raw + i * FTS_EVENT_SIZE;
		u8 kind;
		unsigned int id, type, x, y;

		if (ev[0] == FTS_EVT_NOEVENT)
			break;

		if (ev[0] == FTS_EVT_CONTROLLER_READY) {
			reinit = true;
			break;
		}

		kind = ev[0] & 0xF0;
		if (kind != FTS_EVT_ENTER_POINT &&
		    kind != FTS_EVT_MOTION_POINT &&
		    kind != FTS_EVT_LEAVE_POINT)
			continue;

		id = (ev[1] & 0xF0) >> 4;
		type = ev[1] & 0x0F;
		if (id >= FTS_MAX_TOUCHES)
			continue;

		if (kind == FTS_EVT_LEAVE_POINT) {
			if (ts->down[id]) {
				input_mt_slot(ts->input, id);
				input_mt_report_slot_state(ts->input,
							   MT_TOOL_FINGER, false);
				ts->down[id] = false;
				dirty = true;
			}
			continue;
		}

		if (type != FTS_TOUCH_FINGER)
			continue;

		x = ((u32)ev[3] << 8) | ev[2];
		y = ((u32)ev[5] << 8) | ev[4];

		/* Super-resolution coordinates: 10800 x 24000 -> 1080 x 2400. */
		x = min(x, (unsigned int)FTS_AXIS_X_MAX - 1) / 10;
		y = min(y, (unsigned int)FTS_AXIS_Y_MAX - 1) / 10;
		x = min(x, (unsigned int)ODIN_FTS_X_MAX);
		y = min(y, (unsigned int)ODIN_FTS_Y_MAX);

		input_mt_slot(ts->input, id);
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, true);
		input_report_abs(ts->input, ABS_MT_POSITION_X, x);
		input_report_abs(ts->input, ABS_MT_POSITION_Y, y);
		ts->down[id] = true;
		dirty = true;
	}

	if (!dirty)
		return reinit;

	for (j = 0; j < FTS_MAX_TOUCHES; j++)
		any_down |= ts->down[j];

	input_mt_sync_frame(ts->input);
	input_report_key(ts->input, BTN_TOUCH, any_down);
	input_sync(ts->input);
	ts->any_down = any_down;

	return reinit;
}

static void odin_fts_release_all(struct odin_fts *ts)
{
	unsigned int i;
	bool dirty = false;

	for (i = 0; i < FTS_MAX_TOUCHES; i++) {
		if (!ts->down[i])
			continue;
		input_mt_slot(ts->input, i);
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, false);
		ts->down[i] = false;
		dirty = true;
	}

	if (!dirty)
		return;

	input_mt_sync_frame(ts->input);
	input_report_key(ts->input, BTN_TOUCH, false);
	input_sync(ts->input);
	ts->any_down = false;
}

/*
 * Drain up to FTS_MAX_BATCHES batches from the FIFO.  Each batch is limited
 * to FTS_MAX_READ_EVENTS events so that no SPI transfer exceeds the GENI
 * FIFO path; the loop continues only while the controller reported more
 * events than the current batch could fetch.
 */
static int odin_fts_drain(struct odin_fts *ts)
{
	u8 raw[FTS_EVENT_SIZE * FTS_MAX_READ_EVENTS];
	unsigned int batch;

	for (batch = 0; batch < FTS_MAX_BATCHES; batch++) {
		unsigned int remaining = 0;
		bool reinit;
		int count;

		count = odin_fts_fifo_read_events(ts, raw, FTS_MAX_READ_EVENTS,
						  &remaining);
		if (count < 0)
			return count;
		if (count == 0)
			break;
		if (count > 0) {
			reinit = odin_fts_process_events(ts, raw, count);
			if (reinit)
				return 1;
			if (raw[0] == FTS_EVT_NOEVENT)
				break;
		}
		if (remaining + 1 <= (unsigned int)count)
			break;
	}

	return 0;
}

static void odin_fts_stop_irq(struct odin_fts *ts)
{
	if (!ts->irq_enabled)
		return;

	disable_irq_nosync(ts->irq);
	ts->irq_enabled = false;
}

/*
 * Take the controller offline.  Caller holds ts->lock.  If called from the
 * IRQ thread, disable_irq_nosync() must be used to avoid waiting on itself.
 */
static void odin_fts_reset_state(struct odin_fts *ts)
{
	odin_fts_stop_irq(ts);
	ts->ready = false;
	odin_fts_release_all(ts);
}

static void odin_fts_spi_error(struct odin_fts *ts, int err)
{
	struct device *dev = &ts->spi->dev;

	ts->error_count++;
	if (ts->error_count <= 5)
		dev_warn(dev, "FIFO read failed: %d (errors=%u)\n",
			 err, ts->error_count);
	if (ts->error_count >= 10) {
		dev_err(dev, "too many SPI errors, reinitializing\n");
		odin_fts_reset_state(ts);
	}
}

static irqreturn_t odin_fts_irq_thread(int irq, void *data)
{
	struct odin_fts *ts = data;
	struct device *dev = &ts->spi->dev;
	int ret;

	mutex_lock(&ts->lock);
	if (ts->stopping || !ts->ready) {
		mutex_unlock(&ts->lock);
		return IRQ_HANDLED;
	}

	ret = odin_fts_drain(ts);
	if (ret < 0) {
		odin_fts_spi_error(ts, ret);
	} else if (ret > 0) {
		dev_warn(dev, "controller reset detected, reinitializing\n");
		odin_fts_reset_state(ts);
	}

	if (ts->ready && ts->any_down)
		mod_delayed_work(system_wq, &ts->poll_work,
				 msecs_to_jiffies(FTS_POLL_INTERVAL_MS));
	else if (!ts->ready)
		schedule_delayed_work(&ts->poll_work, 0);

	mutex_unlock(&ts->lock);
	return IRQ_HANDLED;
}

static void odin_fts_poll_work(struct work_struct *work)
{
	struct odin_fts *ts = container_of(to_delayed_work(work),
					   struct odin_fts, poll_work);
	struct device *dev = &ts->spi->dev;
	unsigned long delay = 0;
	bool reschedule = false;
	int ret;

	mutex_lock(&ts->lock);
	if (ts->stopping)
		goto out;

	if (!ts->ready) {
		ret = odin_fts_bringup(ts);
		if (ret) {
			dev_dbg(dev, "bring-up failed (%d), retrying\n", ret);
			schedule_delayed_work(&ts->poll_work,
					      msecs_to_jiffies(FTS_RETRY_INTERVAL_MS));
			goto out;
		}
		if (!ts->irq_enabled) {
			enable_irq(ts->irq);
			ts->irq_enabled = true;
		}
	}

	if (ts->any_down || gpiod_get_value_cansleep(ts->irq_gpio)) {
		ret = odin_fts_drain(ts);
		if (ret < 0) {
			odin_fts_spi_error(ts, ret);
		} else if (ret > 0) {
			dev_warn(dev, "controller reset detected, reinitializing\n");
			odin_fts_reset_state(ts);
		}
	}

	if (ts->ready && ts->any_down) {
		delay = msecs_to_jiffies(FTS_POLL_INTERVAL_MS);
		reschedule = true;
	} else if (!ts->ready) {
		delay = 0;
		reschedule = true;
	}

	if (reschedule)
		schedule_delayed_work(&ts->poll_work, delay);

out:
	mutex_unlock(&ts->lock);
}

static int odin_fts_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct odin_fts *ts;
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->spi = spi;
	spi_set_drvdata(spi, ts);
	mutex_init(&ts->lock);

	spi->mode = SPI_MODE_0;
	spi->bits_per_word = 8;
	ret = spi_setup(spi);
	if (ret)
		return dev_err_probe(dev, ret, "spi_setup failed\n");

	ts->vdd = devm_regulator_get(dev, "vdd");
	if (IS_ERR(ts->vdd))
		return dev_err_probe(dev, PTR_ERR(ts->vdd),
				     "failed to get vdd supply\n");

	ts->avdd = devm_regulator_get(dev, "avdd");
	if (IS_ERR(ts->avdd))
		return dev_err_probe(dev, PTR_ERR(ts->avdd),
				     "failed to get avdd supply\n");

	ts->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ts->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ts->reset_gpio),
				     "failed to get reset GPIO\n");

	ts->irq_gpio = devm_gpiod_get(dev, "irq", GPIOD_IN);
	if (IS_ERR(ts->irq_gpio))
		return dev_err_probe(dev, PTR_ERR(ts->irq_gpio),
				     "failed to get irq GPIO\n");

	ret = regulator_enable(ts->vdd);
	if (ret)
		return dev_err_probe(dev, ret, "failed to enable vdd\n");
	msleep(10);

	ret = regulator_enable(ts->avdd);
	if (ret) {
		dev_err_probe(dev, ret, "failed to enable avdd\n");
		regulator_disable(ts->vdd);
		return ret;
	}
	msleep(10);

	ret = odin_fts_input_init(ts);
	if (ret) {
		dev_err_probe(dev, ret, "failed to register input device\n");
		regulator_disable(ts->avdd);
		regulator_disable(ts->vdd);
		return ret;
	}

	ts->irq = spi->irq;
	if (ts->irq <= 0) {
		dev_err(dev, "missing touch IRQ\n");
		regulator_disable(ts->avdd);
		regulator_disable(ts->vdd);
		return -ENXIO;
	}

	INIT_DELAYED_WORK(&ts->poll_work, odin_fts_poll_work);

	ret = devm_request_threaded_irq(dev, ts->irq, NULL,
					odin_fts_irq_thread,
					IRQF_ONESHOT | IRQF_NO_AUTOEN,
					dev_name(dev), ts);
	if (ret) {
		dev_err_probe(dev, ret, "failed to request IRQ\n");
		regulator_disable(ts->avdd);
		regulator_disable(ts->vdd);
		return ret;
	}

	mutex_lock(&ts->lock);
	ret = odin_fts_bringup(ts);
	if (!ret) {
		enable_irq(ts->irq);
		ts->irq_enabled = true;
	}
	mutex_unlock(&ts->lock);

	if (ret) {
		dev_warn(dev, "initial bring-up failed (%d), will retry\n", ret);
		schedule_delayed_work(&ts->poll_work,
				      msecs_to_jiffies(FTS_RETRY_INTERVAL_MS));
	} else {
		schedule_delayed_work(&ts->poll_work, msecs_to_jiffies(10));
	}

	dev_info(dev, "probed (vdd=%d uV, avdd=%d uV)\n",
		 regulator_get_voltage(ts->vdd),
		 regulator_get_voltage(ts->avdd));
	return 0;
}

static void odin_fts_remove(struct spi_device *spi)
{
	struct odin_fts *ts = spi_get_drvdata(spi);

	mutex_lock(&ts->lock);
	ts->stopping = true;
	mutex_unlock(&ts->lock);
	cancel_delayed_work_sync(&ts->poll_work);

	if (ts->irq_enabled) {
		disable_irq(ts->irq);
		ts->irq_enabled = false;
	}

	mutex_lock(&ts->lock);
	odin_fts_release_all(ts);
	if (ts->ready)
		odin_fts_scan_mode_set(ts, FTS_SCAN_MODE_ACTIVE,
				       FTS_SCAN_DISABLE_SENSING);
	ts->ready = false;
	mutex_unlock(&ts->lock);

	regulator_disable(ts->avdd);
	regulator_disable(ts->vdd);
}

static const struct of_device_id odin_fts_of_match[] = {
	{ .compatible = "xiaomi,odin-fts-spi" },
	{ }
};
MODULE_DEVICE_TABLE(of, odin_fts_of_match);

static struct spi_driver odin_fts_driver = {
	.driver = {
		.name = "odin-fts-spi",
		.of_match_table = odin_fts_of_match,
	},
	.probe = odin_fts_probe,
	.remove = odin_fts_remove,
};
module_spi_driver(odin_fts_driver);

MODULE_DESCRIPTION("FocalTech FTM5 SPI touchscreen driver for Xiaomi MIX 4");
MODULE_LICENSE("GPL");

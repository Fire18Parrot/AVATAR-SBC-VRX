
/* aicmem: /dev/aicmem, file position = address in the chip. For receive tests, see docs/RESEARCH.md. */
#include <linux/miscdevice.h>
static DEFINE_MUTEX(aicmem_lock);
int rwnx_send_aiccall(struct rwnx_hw *hw, u32 *v, u32 *c);
static struct rwnx_hw *aicmem_hw(void)
{
	if (!g_rwnx_plat || !g_rwnx_plat->usbdev || g_rwnx_plat->usbdev->state != USB_UP_ST)
		return NULL;
	return g_rwnx_plat->usbdev->rwnx_hw;
}
static loff_t aicmem_seek(struct file *f, loff_t o, int w)
{
	if (w != SEEK_SET || o < 0 || o > 0xffffffffLL || (o & 3))
		return -EINVAL;
	return f->f_pos = o;
}
static ssize_t aicmem_read(struct file *f, char __user *u, size_t n, loff_t *pos)
{
	struct dbg_mem_block_read_cfm *c;
	struct rwnx_hw *hw;
	size_t done = 0;
	int r = 0;

	if ((n & 3) || (*pos & 3))
		return -EINVAL;
	c = kzalloc(sizeof(*c) + 64, GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	mutex_lock(&aicmem_lock);
	while (done < n) { /* 512: a guess on the safe side, the answer of the firmware carries at most 1024 bytes */
		u32 k = min_t(size_t, n - done, 512);

		hw = aicmem_hw();
		if (!hw) { r = -ENODEV; break; }
		if (k == 4) {
			struct dbg_mem_read_cfm c1 = { 0 };

			r = rwnx_send_dbg_mem_read_req(hw, (u32)*pos, &c1);
			c->memdata[0] = c1.memdata;
		} else {
			r = rwnx_send_dbg_mem_block_read_req(hw, (u32)*pos, k, c);
		}
		if (r) { r = -EIO; break; }
		if (copy_to_user(u + done, c->memdata, k)) { r = -EFAULT; break; }
		done += k;
		*pos += k;
	}
	mutex_unlock(&aicmem_lock);
	kfree(c);
	return done ? done : r;
}
static ssize_t aicmem_write(struct file *f, const char __user *u, size_t n, loff_t *pos)
{
	struct rwnx_hw *hw;
	size_t done = 0;
	u32 v;
	int r = 0;

	if ((n & 3) || (*pos & 3))
		return -EINVAL;
	mutex_lock(&aicmem_lock);
	while (done < n) {
		hw = aicmem_hw();
		if (!hw) { r = -ENODEV; break; }
		if (copy_from_user(&v, u + done, 4)) { r = -EFAULT; break; }
		if (rwnx_send_dbg_mem_block_write_req(hw, (u32)*pos, 4, &v)) { r = -EIO; break; } /* one word per message: slow but simple, a program is loaded only once per start */
		done += 4;
		*pos += 4;
	}
	mutex_unlock(&aicmem_lock);
	return done ? done : r;
}
static long aicmem_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{	/* 0xC008A101: message 0x402 with two words, answer into the same two words */
	u32 v[2], c[4] = { 0 };
	struct rwnx_hw *hw;
	int r;

	if (cmd != 0xC008A101u && cmd != 0xC008A102u)	/* ..102: no answer expected (the chip program never returns) */
		return -ENOTTY;
	if (copy_from_user(v, (void __user *)arg, 8))
		return -EFAULT;
	mutex_lock(&aicmem_lock);
	hw = aicmem_hw();
	r = -ENODEV;
	if (hw) {
		r = rwnx_send_aiccall(hw, v, cmd == 0xC008A102u ? NULL : c);
	}
	mutex_unlock(&aicmem_lock);
	if (r)
		return -EIO;
	return copy_to_user((void __user *)arg, c, 8) ? -EFAULT : 0;
}
static const struct file_operations aicmem_fops = {
	.owner = THIS_MODULE, .llseek = aicmem_seek, .read = aicmem_read, .write = aicmem_write, .unlocked_ioctl = aicmem_ioctl,
};
static struct miscdevice aicmem_dev = { .minor = MISC_DYNAMIC_MINOR, .name = "aicmem", .fops = &aicmem_fops, .mode = 0600 };

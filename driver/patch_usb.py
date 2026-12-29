# adds /dev/aicraw to the driver copy: while it is open, everything from bulk IN 1 goes there in 64 KB pieces
# Appended to the vendor's file and not a driver of its own, because only this file knows the device and its endpoints.
# Why at all: the vendor's receive path takes the 40 MB/s for Wi-Fi packets, runs out of buffers ("rxbuff is running out") and the board hangs [M].
# The numbers inside, all [G]: 64 buffers of 64 KB hold 0.1 s, 24 requests are on their way at a time so that the USB controller never
# waits for us; 18432 = the 17813 bytes of a beacon + 16, rounded up; 500 ms and 100 errors in a row = the chip is gone.
# The driver drops the oldest piece when the reader is too slow: old video is worth nothing.
# The end of a request is no border between recordings: rx and ana look for the magic number.
p="aic8800_fdrv/aicwf_usb.c"; s=open(p).read()
s+=r'''

/* aicraw: raw stream from the data endpoint, see docs/RESEARCH.md */
#include <linux/miscdevice.h>
#include <linux/poll.h>
#define ARN 64
#define ARS 65536
#define ARQ 24
static struct { struct aic_usb_dev *d; struct usb_device *ud; unsigned int in, outp; struct urb *u[ARQ]; u8 *b[ARN]; int len[ARN]; struct usb_anchor an; spinlock_t l; unsigned int sub, done, rd; bool on; u32 over, err, row; wait_queue_head_t w; } ar;
static void aicraw_done(struct urb *u);
static int aicraw_sub(struct urb *u, gfp_t g)
{	/* the next free buffer; called with ar.l held or before start */
	int r;

	usb_fill_bulk_urb(u, ar.ud, ar.in, ar.b[ar.sub % ARN], ARS, aicraw_done, NULL);
	usb_anchor_urb(u, &ar.an);
	r = usb_submit_urb(u, g);
	if (r)
		usb_unanchor_urb(u);
	else
		ar.sub++;
	return r;
}
static void aicraw_done(struct urb *u)
{
	unsigned long f;

	spin_lock_irqsave(&ar.l, f);
	if (ar.on) {
		ar.len[ar.done % ARN] = u->status ? 0 : u->actual_length;
		if (u->status) {
			ar.err++;
			ar.row++;
		} else
			ar.row = 0;
		ar.done++;
		if (ar.sub - ar.rd >= ARN - 1) {	/* reader too slow: drop the oldest */
			ar.rd++;
			ar.over++;
		}
		/* a chip that is gone or stuck fails at once, for ever: no storm of new requests */
		if (u->status != -ESHUTDOWN && u->status != -ENOENT && u->status != -ENODEV && u->status != -EPROTO && u->status != -EPIPE && ar.row < 100)
			aicraw_sub(u, GFP_ATOMIC);
	}
	spin_unlock_irqrestore(&ar.l, f);
	wake_up_interruptible(&ar.w);
}
static int aicraw_open(struct inode *i, struct file *f)
{
	int k, r = 0;

	if (!g_rwnx_plat || !g_rwnx_plat->usbdev || g_rwnx_plat->usbdev->state != USB_UP_ST)
		return -ENODEV;
	if (ar.d)
		return -EBUSY;
	ar.d = g_rwnx_plat->usbdev;
	ar.ud = usb_get_dev(ar.d->udev); ar.in = ar.d->bulk_in_pipe; ar.outp = ar.d->bulk_out_pipe; ar.row = 0;	/* stays valid when the chip vanishes */
	init_usb_anchor(&ar.an); spin_lock_init(&ar.l); init_waitqueue_head(&ar.w);
	ar.sub = ar.done = ar.rd = ar.over = ar.err = 0;
	for (k = 0; k < ARN; k++) { ar.b[k] = kmalloc(ARS, GFP_KERNEL); if (!ar.b[k]) r = -ENOMEM; }
	for (k = 0; k < ARQ; k++) { ar.u[k] = usb_alloc_urb(0, GFP_KERNEL); if (!ar.u[k]) r = -ENOMEM; }
	if (!r) {
		ar.on = true;
		usb_kill_anchored_urbs(&ar.d->rx_submitted);
		usb_kill_anchored_urbs(&ar.d->rx_submitted);
		for (k = 0; k < ARQ && !r; k++) { spin_lock_irq(&ar.l); r = aicraw_sub(ar.u[k], GFP_ATOMIC); spin_unlock_irq(&ar.l); }
	}
	if (r) {
		ar.on = false; usb_kill_anchored_urbs(&ar.an);
		for (k = 0; k < ARN; k++) kfree(ar.b[k]);
		for (k = 0; k < ARQ; k++) usb_free_urb(ar.u[k]);
		usb_put_dev(ar.ud); ar.d = NULL;
	}
	return r;
}
static int aicraw_release(struct inode *i, struct file *f)
{
	int k;

	spin_lock_irq(&ar.l); ar.on = false; spin_unlock_irq(&ar.l);
	usb_kill_anchored_urbs(&ar.an);
	for (k = 0; k < ARQ; k++) usb_free_urb(ar.u[k]);
	for (k = 0; k < ARN; k++) kfree(ar.b[k]);
	usb_put_dev(ar.ud); ar.d = NULL;
	return 0;	/* normal Wi-Fi reception comes back with a driver reload */
}
static ssize_t aicraw_read(struct file *f, char __user *u, size_t n, loff_t *pos)
{	/* one piece per call */
	unsigned int k;
	int l;

	if (n < ARS)
		return -EINVAL;
	if (wait_event_interruptible_timeout(ar.w, READ_ONCE(ar.done) != READ_ONCE(ar.rd), HZ) == 0)
		return -EAGAIN;
	if (signal_pending(current))
		return -EINTR;
	k = ar.rd; l = ar.len[k % ARN];
	if (copy_to_user(u, ar.b[k % ARN], l))
		return -EFAULT;
	spin_lock_irq(&ar.l);
	if (ar.rd == k)
		ar.rd++;
	else
		l = 0;			/* overwritten while copying */
	spin_unlock_irq(&ar.l);
	return l;
}
static ssize_t aicraw_write(struct file *f, const char __user *u, size_t n, loff_t *pos)
{	/* one message to bulk OUT 1; waits until the chip has room */
	int r, got = 0;
	void *b;

	if (!n || n > 18432 || !ar.d)
		return -EINVAL;
	b = memdup_user(u, n);
	if (IS_ERR(b))
		return PTR_ERR(b);
	r = usb_bulk_msg(ar.ud, ar.outp, b, n, &got, 500);
	kfree(b);
	return r ? r : got;
}
static long aicraw_ioctl(struct file *f, unsigned int c, unsigned long a) { return c == 0xA201 ? ar.over : c == 0xA202 ? ar.err & 0xffff : -ENOTTY; }
static const struct file_operations aicraw_fops = { .owner = THIS_MODULE, .open = aicraw_open, .release = aicraw_release, .read = aicraw_read, .write = aicraw_write, .unlocked_ioctl = aicraw_ioctl };
struct miscdevice aicraw_dev = { .minor = MISC_DYNAMIC_MINOR, .name = "aicraw", .fops = &aicraw_fops, .mode = 0600 };
'''
open(p,"w").write(s)
# hooks into the places patch_driver.sh made for aicmem, so it has to run after it
p="aic8800_fdrv/rwnx_main.c"; s=open(p).read()
s=s.replace("\tmisc_register(&aicmem_dev);\n","\tmisc_register(&aicmem_dev);\n\tmisc_register(&aicraw_dev);\n").replace("\tmisc_deregister(&aicmem_dev);\n","\tmisc_deregister(&aicmem_dev);\n\tmisc_deregister(&aicraw_dev);\n").replace("static struct miscdevice aicmem_dev","extern struct miscdevice aicraw_dev;\nstatic struct miscdevice aicmem_dev",1); open(p,"w").write(s)

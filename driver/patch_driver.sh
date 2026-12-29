#!/bin/bash
# on the board: fresh copy of the driver + my changes (needs /root/aicmem.c), then build. The installed driver is not touched.
# always from the original files: patching twice would fail at the asserts below
set -e; cd /root/aic/aic8800; O=$(ls -d /usr/src/aic8800-usb*/USB/driver_fw/drivers/aic8800/aic8800_fdrv); cp $O/rwnx_main.c $O/rwnx_msg_tx.c $O/rwnx_tx.c $O/aicwf_usb.c $O/aicwf_txrxif.c $O/rwnx_rx.c aic8800_fdrv/
cat >> aic8800_fdrv/rwnx_msg_tx.c <<'C'

int rwnx_send_aiccall(struct rwnx_hw *hw, u32 *v, u32 *c)
{
	struct dbg_mem_write_req *q = rwnx_msg_zalloc(DBG_MEM_WRITE_REQ, TASK_DBG, DRV_TASK_ID, sizeof(*q));

	if (!q)
		return -ENOMEM;
	q->memaddr = v[0];
	q->memdata = v[1];
	return c ? rwnx_send_msg(hw, q, 1, DBG_MEM_WRITE_CFM, c) : rwnx_send_msg(hw, q, 0, 0, NULL);
}
C
python3 - <<'P'
p="aic8800_fdrv/rwnx_main.c"; s=open(p).read(); c=open("/root/aicmem.c").read()
a="static int __init rwnx_mod_init(void)\n{\n"; b="static void __exit rwnx_mod_exit(void)\n{\n"; assert s.count(a)==1 and s.count(b)==1
s=s.replace(a,c+"\n"+a+"\tmisc_register(&aicmem_dev);\n").replace(b,b+"\tmisc_deregister(&aicmem_dev);\n")
# The channel list has a fixed length [M: longer ones crash], so three channels nobody needs here give their places away. 5839 is the VTX's own
# frequency and no Wi-Fi channel: tuning there works [M]
for x,y in (("CHAN(5825), ","CHAN(5840), "),("CHAN(5805), ","CHAN(5820), "),("CHAN(5785), ","CHAN(5839), ")): assert s.count(x)==1; s=s.replace(x,y)
open(p,"w").write(s)
# my packets: short guard interval from radiotap; all 5 GHz levels at txlvl dBm (as the driver counts them), nothing louder
p="aic8800_fdrv/rwnx_tx.c"; s=open(p).read()
# the beacon packet needs the short guard interval; the vendor's code reads that wish from the packet and only logs it
a='AICWFDBG(LOGDEBUG, "  sgi\\n");'; i=s.index(a); s=s[:i]+a+" sgi_tx = 1;"+s[i+len(a):]
a="    u8_l tid, rate_fmt = FORMATMOD_NON_HT, rate_idx = 0, txsig_bw = PHY_CHNL_BW_20;\n"; assert s.count(a)==1; s=s.replace(a,a+"    u32 sgi_tx = 0;\n")
a="((rate_idx << MCS_INDEX_TX_RCX_OFT) & MCS_INDEX_TX_RCX_MASK); // from radiotap"; assert s.count(a)==1; s=s.replace(a,a[:-len("; // from radiotap")]+" | (sgi_tx << SHORT_GI_TX_RCX_OFT);")
open(p,"w").write(s)
p="aic8800_fdrv/rwnx_msg_tx.c"; s=open(p).read()
a="        txpwr_lvl_req->txpwr_lvl_v3  = *txpwr_lvl_v3;\n"; assert s.count(a)==1
# 0 dBm unless asked otherwise: [M] enough on a desk. rx sends its power with every packet instead and does not use this
s=s.replace(a,"        memset(txpwr_lvl_v3->pwrlvl_11a_5g, txlvl, sizeof(txpwr_lvl_v3->pwrlvl_11a_5g)); memset(txpwr_lvl_v3->pwrlvl_11n_11ac_5g, txlvl, sizeof(txpwr_lvl_v3->pwrlvl_11n_11ac_5g)); memset(txpwr_lvl_v3->pwrlvl_11ax_5g, txlvl, sizeof(txpwr_lvl_v3->pwrlvl_11ax_5g)); printk(KERN_INFO \"avatar: 5 GHz level %d\\n\", txlvl);\n"+a)
a="int rwnx_send_txpwr_lvl_v3_req(struct rwnx_hw *rwnx_hw)\n"; assert s.count(a)==1; s=s.replace(a,"static int txlvl = 0;\nmodule_param(txlvl, int, 0444);\n"+a)
open(p,"w").write(s)
# ordinary Wi-Fi reception is not needed and crashed the receive thread (NULL pointer in rwnx_rxdataind_aicwf when a packet came while the interface was being
# set up; the next USB disconnect then waited for that thread for ever and the board hung): throw every received packet away. wifirx=1 brings it back.
p="aic8800_fdrv/rwnx_rx.c"; s=open(p).read()
f="u8 rwnx_rxdataind_aicwf(struct rwnx_hw *rwnx_hw, void *hostid, void *rx_priv)\n{\n"; assert s.count(f)==1; i=s.index(f)
# 2500: only to be sure that the line found belongs to this function
a="    REG_SW_SET_PROFILING(rwnx_hw, SW_PROF_RWNXDATAIND);\n"; j=s.index(a,i); assert j-i<2500
s=s[:j]+"    if (!wifirx) { dev_kfree_skb(skb); return 0; }\n"+s[j:]
s=s[:i]+"static int wifirx;\nmodule_param(wifirx, int, 0644);\n"+s[i:]
open(p,"w").write(s)
P
# packets of our own in monitor mode need this switch; the vendor's default is off
[ -f /root/patch_usb.py ] && python3 /root/patch_usb.py
sed -i "s/^\(CONFIG_RWNX_MON_XMIT *[?:]*= *\)n/\1y/" aic8800_fdrv/Makefile
make -j6 -C /lib/modules/$(uname -r)/build M=$PWD > /root/aic/build.log 2>&1 || { grep -E "error" /root/aic/build.log | head; exit 1; }
ls -l aic8800_fdrv/aic8800_fdrv.ko; sync

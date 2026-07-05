/* SPDX-License-Identifier: Apache-2.0 */
#include "crashrec.h"

#include <errno.h>
#include <string.h>

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

int crashrec_parse(const uint8_t *d, size_t n, struct crash_record *o)
{
	const uint8_t *r;
	size_t len;

	memset(o, 0, sizeof(*o));
	if (n < 4)
		return -EBADMSG;
	o->version = d[0];
	if (o->version != 1 && o->version != 2)
		return -EBADMSG; /* an unknown layout: do not guess */
	o->valid = (d[1] & 1u) != 0;
	o->acknowledged = (d[1] & 2u) != 0;
	o->record_len = le16(&d[2]);
	if (!o->valid)
		return 0; /* <version> <flags> 00 00 */
	len = o->record_len;
	if (n < 4u + len || len > CRASHREC_FULL)
		return -EBADMSG;
	r = &d[4];
	if (len >= 28) {
		o->reason = le16(&r[24]);
		o->rec_flags = le16(&r[26]);
	}
	if (len >= 96) {
		o->have_regs = true;
		for (int i = 0; i < 8; i++)
			o->regs[i] = le32(&r[64 + 4 * i]);
	}
	if (len >= 124) {
		o->have_fault = true;
		o->cfsr = le32(&r[96]);
		o->hfsr = le32(&r[100]);
		o->mmfar = le32(&r[104]);
		o->bfar = le32(&r[108]);
		o->afsr = le32(&r[112]);
		o->shcsr = le32(&r[116]);
		o->icsr = le32(&r[120]);
	}
	if (len >= CRASHREC_FULL) {
		o->have_full = true;
		o->assert_pc = le32(&r[124]);
		o->assert_lr = le32(&r[128]);
		o->assert_line = le32(&r[132]);
		if (r[136 + 15] == 'R') { /* written by repo 3's fault hook */
			o->have_task = true;
			memcpy(o->task, &r[136], 12);
			o->task[12] = '\0';
			o->trace_id = r[136 + 12];
			o->task_index = r[136 + 13];
			o->vectactive = r[136 + 14];
		}
		o->stack_base = le32(&r[152]);
		o->stack_len = le16(&r[156]);
	}
	o->have_ext = n >= 4u + len + CRASHREC_EXT;
	return 0;
}

const char *crashrec_reason_name(uint16_t reason)
{
	static const char *const names[] = {"none",	     "HardFault",  "MemManage",
					    "BusFault",	     "UsageFault", "NMI",
					    "unhandled IRQ", "assert",	   "WWDG early wake-up"};

	return reason < sizeof(names) / sizeof(names[0]) ? names[reason] : "unknown";
}

void crashrec_json(struct jbuf *b, const struct crash_record *c)
{
	jb_printf(b, "{\"version\":%u,\"valid\":%s,\"acknowledged\":%s,\"record_len\":%u",
		  c->version, c->valid ? "true" : "false", c->acknowledged ? "true" : "false",
		  c->record_len);
	if (c->valid && c->record_len >= 28)
		jb_printf(b, ",\"reason\":\"%s\"", crashrec_reason_name(c->reason));
	if (c->have_regs)
		jb_printf(b, ",\"lr\":\"0x%08x\",\"pc\":\"0x%08x\",\"xpsr\":\"0x%08x\"", c->regs[5],
			  c->regs[6], c->regs[7]);
	if (c->have_fault)
		jb_printf(b, ",\"cfsr\":\"0x%08x\",\"hfsr\":\"0x%08x\",\"bfar\":\"0x%08x\"",
			  c->cfsr, c->hfsr, c->bfar);
	if (c->have_full)
		jb_printf(b, ",\"assert_line\":%u", c->assert_line);
	if (c->have_task) {
		jb_raw(b, ",\"task\":");
		jb_str(b, c->task);
		jb_printf(b, ",\"vectactive\":%u", c->vectactive);
	}
	jb_printf(b, ",\"truncated\":%s}", c->valid && !c->have_full ? "true" : "false");
}

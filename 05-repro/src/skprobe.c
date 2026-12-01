// skprobe —— 不依赖 shell/libc 的 SKRoot 通道探针（aarch64, freestanding static）
//   skprobe lite [cmd args...]      用 Lite 48 字符密钥提权，然后 exec 后续命令
//   skprobe alloc <size>            0x30 分配，打印返回地址
//   skprobe read <addr>             0x32 读 1 字节（addr=0 → 返回 KASLR slide）
//   skprobe write <addr> <byte>     0x31 写 1 字节
//   skprobe exec <addr> <size>      0x33 执行并打印返回值
//   skprobe poke <addr> [value]     分配→写入 "ldr/str 到 addr 后 ret" 的内核 stub→执行（改内核全局用）
//   skprobe kmsg                    原始 syslog(2) 读内核日志（需 root）
//   skprobe plant [bump_off]        在 .init.text 里种 idle_mem_start/next/end 三条 marker
//                                   （运行时写，值 = 运行时 VA；bump_off 默认 0x2000）
typedef long s64;
typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;

static inline s64 sc6(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e) {
	register s64 x8 asm("x8") = n;
	register s64 x0 asm("x0") = a;
	register s64 x1 asm("x1") = b;
	register s64 x2 asm("x2") = c;
	register s64 x3 asm("x3") = d;
	register s64 x4 asm("x4") = e;
	asm volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
	return x0;
}
#define SYS_write 64
#define SYS_execve 221
#define SYS_getresuid 148
#define SYS_getresgid 150
#define SYS_exit 93
#define SYS_syslog 116

static char g_kmsg[1 << 19];
static char g_buf[128];

static const char KEY[49] = "OUkrookGCIkbim3PzzTdlCytSNu5le9VMFekA9IcUKlMmGGn";

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void out(const char *s) { sc6(SYS_write, 1, (s64)s, slen(s), 0, 0); }
static void outhex(u64 v) {
	char b[20];
	const char *h = "0123456789abcdef";
	b[0] = '0'; b[1] = 'x';
	for (int i = 0; i < 16; i++) b[2 + i] = h[(v >> (60 - 4 * i)) & 0xF];
	b[18] = '\n';
	sc6(SYS_write, 1, (s64)b, 19, 0, 0);
}
static u64 parsehex(const char *s) {
	u64 v = 0;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
	for (; *s; s++) {
		int c = *s, d;
		if (c >= '0' && c <= '9') d = c - '0';
		else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
		else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
		else break;
		v = (v << 4) | (u64)d;
	}
	return v;
}

// 组包：key(48) | mask(18) | req'(18) | 0
static void build(char *buf, u8 cmd, u8 arg, u64 addr, u32 size, u32 pages) {
	u8 req[18];
	req[0] = cmd; req[1] = arg;
	for (int i = 0; i < 8; i++) req[2 + i] = (u8)(addr >> (8 * i));
	for (int i = 0; i < 4; i++) req[10 + i] = (u8)(size >> (8 * i));
	for (int i = 0; i < 4; i++) req[14 + i] = (u8)(pages >> (8 * i));
	for (int i = 0; i < 48; i++) buf[i] = KEY[i];
	for (int i = 0; i < 18; i++) {
		u8 b = req[i], m, o;
		if (b == 0) { m = 1; o = 0xFF; }
		else if (b == 1) { m = 2; o = 0xFF; }
		else { m = 1; o = (u8)(b - 1); }
		buf[48 + i] = m;
		buf[66 + i] = o;
	}
	buf[84] = 0;
}

static void lite_escalate(void) {
	char k[64];
	for (int i = 0; i < 48; i++) k[i] = KEY[i];
	k[48] = 0;
	sc6(SYS_execve, (s64)k, 0, 0, 0, 0);
}

static u64 result_from_ids(void) {
	u32 r = 0, e = 0, s = 0, rg = 0, eg = 0, sg = 0;
	sc6(SYS_getresuid, (s64)&r, (s64)&e, (s64)&s, 0, 0);
	sc6(SYS_getresgid, (s64)&rg, (s64)&eg, (s64)&sg, 0, 0);
	return ((u64)sg << 32) | (u64)s;
}

static u64 chan_alloc(u32 size) {
	build(g_buf, 0x30, 0, 0, size, (size + 0xFFF) >> 12);
	sc6(SYS_execve, (s64)g_buf, 0, 0, 0, 0);
	return result_from_ids();
}
static void chan_write(u64 addr, u8 val) {
	build(g_buf, 0x31, val, addr, 0, 0);
	sc6(SYS_execve, (s64)g_buf, 0, 0, 0, 0);
}
static u64 chan_read(u64 addr) {
	build(g_buf, 0x32, 0, addr, 0, 0);
	sc6(SYS_execve, (s64)g_buf, 0, 0, 0, 0);
	return result_from_ids();
}
static u64 chan_exec(u64 addr, u32 size) {
	build(g_buf, 0x33, 0, addr, size, (size + 0xFFF) >> 12);
	sc6(SYS_execve, (s64)g_buf, 0, 0, 0, 0);
	return result_from_ids();
}

/* ---- idle marker 常量与逐字节写 ---- */
#define INIT_TEXT_OFF     0x1A00000ULL
#define INIT_TEXT_END_OFF 0x1A8567CULL

static const char IDLE_START[] = "idle_mem_start.576b1fdc5cf2a37f8b0ceb0aaae2994b";
static const char IDLE_NEXT[]  = "idle_mem_next.aebac350a93a132dbe921caac01888a5";
static const char IDLE_END[]   = "idle_mem_end.12d478816ccc2405ea6a0e394ab2e7cf";

static void chan_write_buf(u64 addr, const u8 *p, u32 n) {
	for (u32 i = 0; i < n; i++) chan_write(addr + (u64)i, p[i]);
}

/* 读 8 字节 / 通过线性别名写任意内核 VA（image 段 RO 页也能写） */
static u64 rd64(u64 a) {
	u64 v = 0;
	for (int i = 0; i < 8; i++) v |= ((u64)(u8)chan_read(a + (u64)i)) << (8 * i);
	return v;
}
static u64 alias_of(u64 base, u64 va, u64* phys_out) {
	u64 kvo = rd64(base + 0x1973764ULL);   /* kimage_voffset */
	u64 msa = 0x80000000ULL; /* memstart_addr（SoC RAM 起点，实测 base-kvo=0x80080000 吻合） */
	if (phys_out) *phys_out = va - kvo;
	return ((va - kvo) - msa) | 0xffffffc000000000ULL;
}

/* 官方布局：三条记录贴在 .init.text 末尾（App/init 从区首开始分配 hook，不会踩到末尾），
 *   start 记录 = 区首 VA，next 记录 = 区首+0x1000，end 记录 = 区尾 VA */
static int plant_markers_end(u64 base) {
	const char *txt[3] = { IDLE_START, IDLE_NEXT, IDLE_END };
	u64 init = base + INIT_TEXT_OFF;
	u64 iend = base + INIT_TEXT_END_OFF;
	u64 slots[3] = { iend - 0x200, iend - 0x1C0, iend - 0x180 };
	u64 vals[3] = { init, init + 0x1000ULL, iend };
	int bad = 0;

	out("plant2 init="); outhex(init);
	out("plant2 next="); outhex(vals[1]);
	out("plant2 end ="); outhex(iend);

	for (int i = 0; i < 3; i++) {
		u64 a = slots[i];
		int n = slen(txt[i]);
		u8 vb[8];
		for (int k = 0; k < 8; k++) vb[k] = (u8)(vals[i] >> (8 * k));
		out("write rec"); outhex(a);
		chan_write_buf(a, (const u8 *)txt[i], (u32)n);
		chan_write(a + (u64)n, 0);
		chan_write_buf(a + (u64)n + 1, vb, 8);
	}
	for (int i = 0; i < 3; i++) {
		u64 a = slots[i];
		int n = slen(txt[i]);
		int ok = 1;
		for (int k = 0; k < n; k++)
			if ((u8)chan_read(a + (u64)k) != (u8)txt[i][k]) { ok = 0; break; }
		u64 got = 0;
		for (int k = 0; k < 8; k++)
			got |= ((u64)(u8)chan_read(a + (u64)n + 1 + (u64)k)) << (8 * k);
		out(ok ? "verify OK " : "verify BAD"); outhex(a);
		out("  value="); outhex(got);
		if (!ok || got != vals[i]) bad++;
	}
	return bad;
}

/* poke 用的内核 stub：
	movz x9, #t0 ; movk x9,#t1,lsl16 ; movk x9,#t2,lsl32 ; movk x9,#t3,lsl48
	str  wzr|w10, [x9] ; ret
*/
/* 返回 0 = 三条记录写入并校验通过 */
static int plant_markers(u64 base, u64 bump_off) {
	const char *txt[3] = { IDLE_START, IDLE_NEXT, IDLE_END };
	u64 offs[3] = { 0x100, 0x140, 0x180 };
	u64 init = base + INIT_TEXT_OFF;
	u64 iend = base + INIT_TEXT_END_OFF;
	u64 vals[3];
	vals[0] = init;
	vals[1] = init + bump_off;
	vals[2] = iend;
	out("plant base="); outhex(base);
	out("plant init="); outhex(init);
	out("plant bump="); outhex(vals[1]);
	out("plant end ="); outhex(iend);

	for (int i = 0; i < 3; i++) {
		u64 a = init + offs[i];
		int n = slen(txt[i]);
		u8 vb[8];
		for (int k = 0; k < 8; k++) vb[k] = (u8)(vals[i] >> (8 * k));
		out("write rec"); outhex(a);
		chan_write_buf(a, (const u8 *)txt[i], (u32)n);
		chan_write(a + (u64)n, 0);
		chan_write_buf(a + (u64)n + 1, vb, 8);
		u32 total = (u32)n + 1 + 8;
		while (total % 4) { chan_write(a + (u64)total, 0); total++; }
	}

	int bad = 0;
	for (int i = 0; i < 3; i++) {
		u64 a = init + offs[i];
		int n = slen(txt[i]);
		int ok = 1;
		for (int k = 0; k < n; k++) {
			if ((u8)chan_read(a + (u64)k) != (u8)txt[i][k]) { ok = 0; break; }
		}
		u64 got = 0;
		for (int k = 0; k < 8; k++) got |= ((u64)(u8)chan_read(a + (u64)n + 1 + (u64)k)) << (8 * k);
		out(ok ? "verify text OK " : "verify text BAD");
		outhex(a);
		out("  value="); outhex(got);
		if (!ok || got != vals[i]) bad++;
	}
	return bad;
}

static void build_poke(u8 *s, u64 target, u32 value) {	u32 insn[7];
	int n = 0;
	insn[n++] = 0xD2800000u | (((u32)(target & 0xFFFF) << 5) & 0x1FFFE0) | 9u;
	insn[n++] = 0xF2A00000u | (((u32)((target >> 16) & 0xFFFF) << 5) & 0x1FFFE0) | 9u;
	insn[n++] = 0xF2C00000u | (((u32)((target >> 32) & 0xFFFF) << 5) & 0x1FFFE0) | 9u;
	insn[n++] = 0xF2E00000u | (((u32)((target >> 48) & 0xFFFF) << 5) & 0x1FFFE0) | 9u;
	if (value == 0) {
		insn[n++] = 0xB900013Fu;                 // str wzr, [x9]
	} else {
		insn[n++] = 0x52800000u | (((value & 0xFFFF) << 5) & 0x1FFFE0) | 10u;  // movz w10,#v
		insn[n++] = 0xB900012Au;                 // str w10, [x9]
	}
	insn[n++] = 0xD65F03C0u;                     // ret
	for (int i = 0; i < n * 4; i++) s[i] = (u8)(insn[i / 4] >> (8 * (i % 4)));
}

static void show_ids(const char *tag) {
	out(tag);
	outhex(result_from_ids());
}

__attribute__((naked, noreturn)) void _start(void) {
	asm volatile("mov x0, sp\n\t"
	             "bl cstart\n\t"
	             "mov x0, #1\n\t"
	             "mov x8, #93\n\t"
	             "svc #0\n");
}

void cstart(s64 *sp) {
	s64 argc = sp[0];
	char **argv = (char **)(sp + 1);

	if (argc < 2) {
		out("usage: skprobe lite|alloc|read|write|exec|poke|kmsg <args>\n");
		sc6(SYS_exit, 1, 0, 0, 0, 0);
	}
	const char *mode = argv[1];

	if (mode[0] == 'l' && mode[1] == 'i') {                 // lite
		char k[64];
		for (int i = 0; i < 48; i++) k[i] = KEY[i];
		k[48] = 0;
		sc6(SYS_execve, (s64)k, 0, 0, 0, 0);
		show_ids("after-lite ");
		if (argc >= 3) {
			sc6(SYS_execve, (s64)argv[2], (s64)(argv + 2), 0, 0, 0);
			out("exec failed\n");
		}
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'a') {                                   // alloc
		u32 size = argc >= 3 ? (u32)parsehex(argv[2]) : 0x1000;
		if (!size) size = 0x1000;
		u64 a = chan_alloc(size);
		(void)a;
		show_ids("alloc ");
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'r') {                                   // read
		u64 addr = argc >= 3 ? parsehex(argv[2]) : 0;
		u64 v = chan_read(addr);
		(void)v;
		show_ids("read ");
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'w') {                                   // write
		u64 addr = argc >= 3 ? parsehex(argv[2]) : 0;
		u8 val = (u8)(argc >= 4 ? parsehex(argv[3]) : 0);
		chan_write(addr, val);
		out("write sent\n");
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'e') {                                   // exec
		lite_escalate();
		u64 addr = argc >= 3 ? parsehex(argv[2]) : 0;
		u32 size = argc >= 4 ? (u32)parsehex(argv[3]) : 0x1000;
		u64 v = chan_exec(addr, size);
		(void)v;
		show_ids("exec ");
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'S') {                                  // S <off> <count>：按 8 字节扫描并打印
		u64 base = chan_read(0);
		u64 off = argc >= 3 ? parsehex(argv[2]) : 0;
		int n = argc >= 4 ? (int)parsehex(argv[3]) : 32;
		for (int i = 0; i < n; i++) {
			u64 a = base + off + (u64)(i * 8);
			u64 v = rd64(a);
			outhex(a); out("  = "); outhex(v);
		}
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'V') {                                  // V：打印 kimage_voffset / memstart_addr 两组候选
		u64 base = chan_read(0);
		out("base="); outhex(base);
		out("A@0x1973754="); outhex(rd64(base + 0x1973754ULL));
		out("A@0x1973764="); outhex(rd64(base + 0x1973764ULL));
		out("B@0x1973D08="); outhex(rd64(base + 0x1973D08ULL));
		out("B@0x1973D18="); outhex(rd64(base + 0x1973D18ULL));
		out("D00="); outhex(rd64(base + 0x1973D00ULL));
		out("D10="); outhex(rd64(base + 0x1973D10ULL));
		out("D20="); outhex(rd64(base + 0x1973D20ULL));
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'C') {                                  // chk <off>：读 base+off 的 1 字节
		u64 base = chan_read(0);
		u64 off = argc >= 3 ? parsehex(argv[2]) : 0;
		out("chk base="); outhex(base);
		out("  byte="); outhex((u64)(u8)chan_read(base + off));
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'A') {                                  // aliaspoke <va> <val>：走线性别名写
		u64 base = chan_read(0);
		u64 va = argc >= 3 ? parsehex(argv[2]) : 0;
		u8 val = (u8)(argc >= 4 ? parsehex(argv[3]) : 0);
		u64 phys = 0;
		u64 lin = alias_of(base, va, &phys);
		out("aliaspoke phys="); outhex(phys);
		out("aliaspoke lin ="); outhex(lin);
		chan_write(lin, val);
		out("aliaspoke done\n");
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'R') {                                  // plant3：区首记录 + start=区首+0x2000
		u64 base = chan_read(0);
		int bad = plant_markers(base, 0x2000ULL);
		out(bad ? "plant3 ERRORS\n" : "plant3 done OK\n");
		sc6(SYS_exit, bad ? 3 : 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'q') {                                   // plant2（末尾布局）
		lite_escalate();
		u64 base = chan_read(0);
		if (!base) { out("no slide\n"); sc6(SYS_exit, 2, 0, 0, 0, 0); }
		int bad = plant_markers_end(base);
		out(bad ? "plant2 ERRORS\n" : "plant2 done OK\n");
		sc6(SYS_exit, bad ? 3 : 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'p' && mode[1] == 'l') {                  // plant
		u64 bump_off = argc >= 3 ? parsehex(argv[2]) : 0x2000ULL;
		lite_escalate();
		u64 base = chan_read(0);
		if (!base) { out("no slide\n"); sc6(SYS_exit, 2, 0, 0, 0, 0); }
		int bad = plant_markers(base, bump_off);
		out(bad ? "plant ERRORS\n" : "plant done OK\n");
		sc6(SYS_exit, bad ? 3 : 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'p') {                                   // poke
		lite_escalate();
		u64 target = argc >= 3 ? parsehex(argv[2]) : 0;
		u32 value = argc >= 4 ? (u32)parsehex(argv[3]) : 0;
		u64 mem = chan_alloc(0x1000);
		if (!mem) { out("alloc failed\n"); sc6(SYS_exit, 2, 0, 0, 0, 0); }
		u8 stub[32];
		build_poke(stub, target, value);
		for (int i = 0; i < 28; i++) chan_write(mem + (u64)i, stub[i]);
		u64 r = chan_exec(mem, 0x1000);
		(void)r;
		out("poke done\n");
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'd') {					// dump <addr> <len>
		u64 addr = argc >= 3 ? parsehex(argv[2]) : 0;
		u32 len = argc >= 4 ? (u32)parsehex(argv[3]) : 64;
		char line[80];
		const char* hx = "0123456789abcdef";
		for (u32 i = 0; i < len; i += 16) {
			int n = 0;
			for (int j = 0; j < 16 && i + (u32)j < len; j++) {
				u8 v = (u8)chan_read(addr + (u64)i + (u64)j);
				line[n++] = hx[v >> 4]; line[n++] = hx[v & 15]; line[n++] = 32;
			}
			line[n++] = 10;
			sc6(SYS_write, 1, (s64)line, n, 0, 0);
		}
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'f') {					// dumpf <addr> <len> <path>
		u64 addr = argc >= 3 ? parsehex(argv[2]) : 0;
		u32 len = argc >= 4 ? (u32)parsehex(argv[3]) : 256;
		const char* path = argc >= 5 ? argv[4] : "/data/local/tmp/mod.bin";
		s64 fd = sc6(56, -100, (s64)path, 0x241, 0644, 0);   /* openat */
		if (fd < 0) { out("open failed"); sc6(SYS_exit, 3, 0, 0, 0, 0); }
		u8 chunk[256];
		u32 done = 0;
		while (done < len) {
			u32 n = (len - done < 256) ? (len - done) : 256;
			for (u32 i = 0; i < n; i++) chunk[i] = (u8)chan_read(addr + (u64)(done + i));
			sc6(SYS_write, fd, (s64)chunk, (s64)n, 0, 0);
			done += n;
		}
		sc6(57, fd, 0, 0, 0, 0);   /* close */
		out("dumpf ok");
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	if (mode[0] == 'k') {                                   // kmsg
		s64 sz = sc6(SYS_syslog, 10, 0, 0, 0, 0);
		if (sz <= 0 || sz > (s64)sizeof(g_kmsg)) sz = (s64)sizeof(g_kmsg);
		s64 r = sc6(SYS_syslog, 3, (s64)g_kmsg, sz, 0, 0);
		if (r <= 0) { out("syslog denied\n"); sc6(SYS_exit, 2, 0, 0, 0, 0); }
		sc6(SYS_write, 1, (s64)g_kmsg, r, 0, 0);
		sc6(SYS_exit, 0, 0, 0, 0, 0);
	}
	out("unknown mode\n");
	sc6(SYS_exit, 1, 0, 0, 0, 0);
}

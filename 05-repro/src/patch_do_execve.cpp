#pragma once
#include "patch_do_execve.h"
#include "analyze/base_func.h"
#include "3rdparty/aarch64_asm_helper.h"

using namespace asmjit;
using namespace asmjit::a64;
using namespace asmjit::a64::Predicate;

#define MAX_ERRNO	4095
#define TIF_SECCOMP 11

/* ============================ SKRoot Pro 通道协议 ============================
 * 对端：SKRootPro 4.2.0 静态库 module_base_kernel_request.o（LLVM IR 已解）
 *
 *   send_kernel_request(key, cmd, arg, addr, size, pages, &out)
 *     → 缓冲区 = key(48) | mask(18) | req(18) | '\0'
 *     → syscall(221 = execve, buf, NULL, NULL)
 *
 *   req 为 18 字节 packed 小端结构：
 *     +0  u8   cmd       0x30 分配可执行内核内存 / 0x31 写 1 字节 / 0x32 读 1 字节
 *                        0x33 执行内核代码 / 0x34 设置 suid+sgid
 *     +1  u8   arg       0x31 时为待写入的字节
 *     +2  u64  addr      目标内核地址（0x30 时为 0）
 *     +10 u32  size      0x30/0x33 为页对齐后的字节数
 *     +14 u32  pages     页数
 *
 *   对端发送前逐字节改写，避免出现 '\0' 截断路径：
 *     req==0 → 0xFF, mask=1;  req==1 → 0xFF, mask=2;  其它 → req-1, mask=1
 *   内核侧还原：req[i] = req'[i] + mask[i]
 *
 *   返回值通道（0x30 / 0x32 / 0x33）：cred->suid = 低 32 位，cred->sgid = 高 32 位
 *   对端用 getresuid/getresgid 取第三项（saved id）拼回 64 位地址。
 * ========================================================================== */

#define PRO_REQ_LEN       18
#define PRO_MASK_LEN      18
#define PRO_OFF_ARG       1
#define PRO_OFF_ADDR      2
#define PRO_OFF_SIZE      10
#define PRO_OFF_PAGES     14

#define PRO_CMD_ALLOC     0x30
#define PRO_CMD_WRITE     0x31
#define PRO_CMD_READ      0x32
#define PRO_CMD_EXEC      0x33
#define PRO_CMD_SET_IDS   0x34

/* ----------------------- 裸指令编码（asmjit 未直接提供） ----------------------- */
static void pro_emit_raw_insn(Assembler* a, uint32_t insn) {
	a->embed((const uint8_t*)&insn, sizeof(insn));
}
// DC CVAU, Xt   = sys #3, c7, c11, #1, Xt
static void pro_emit_dc_cvau(Assembler* a, uint32_t rt) { pro_emit_raw_insn(a, 0xD50B7B20u | (rt & 0x1Fu)); }
// IC IVAU, Xt   = sys #3, c7, c5,  #1, Xt
static void pro_emit_ic_ivau(Assembler* a, uint32_t rt) { pro_emit_raw_insn(a, 0xD50B7520u | (rt & 0x1Fu)); }
static void pro_emit_dsb_ish(Assembler* a) { pro_emit_raw_insn(a, 0xD5033B9Fu); }
static void pro_emit_isb(Assembler* a) { pro_emit_raw_insn(a, 0xD5033FDFu); }

PatchDoExecve::PatchDoExecve(const PatchBase& patch_base, const KernelSymbolOffset& sym) : PatchBase(patch_base) {
	init_do_execve_param(sym);
}
PatchDoExecve::~PatchDoExecve() {}

void PatchDoExecve::init_do_execve_param(const KernelSymbolOffset& sym) {
	struct ExecveCandidate {
		SymbolRegion execve_sym;
		uint8_t filename_reg = 0;
		bool is_single_char_ptr = false;
	};
	auto set_execve_param = [this](const ExecveCandidate& c) {
		if (!c.execve_sym || c.execve_sym.size == 0) return false;
		m_doexecve_reg_param.do_execve_addr = static_cast<uint32_t>(c.execve_sym.offset);
		m_doexecve_reg_param.do_execve_filename_reg = c.filename_reg;
		m_doexecve_reg_param.is_single_char_ptr = c.is_single_char_ptr;
		return true;
	};
	ExecveCandidate best{};
	auto try_update_best = [&best](SymbolRegion execve_sym, uint8_t filename_reg, bool is_single_char_ptr) {
		if (!execve_sym || execve_sym.size == 0) return;
		if (!best.execve_sym || execve_sym.size > best.execve_sym.size) {
			best.execve_sym = execve_sym;
			best.filename_reg = filename_reg;
			best.is_single_char_ptr = is_single_char_ptr;
		}
	};
	if (m_kernel_ver_parser.is_kernel_version_less("3.14.0")) {
		try_update_best(sym.do_execve_common, 0, true);
		try_update_best(sym.do_execve, 0, true);
	} else {
		try_update_best(sym.__do_execve_file, 1, false);
		try_update_best(sym.do_execveat_common, 1, false);
		try_update_best(sym.do_execve, 0, false);
		try_update_best(sym.do_execveat, 1, false);
		try_update_best(sym.do_execve_common, 0, false);
	}
	set_execve_param(best);
	m_doexecve_reg_param.do_execve_addr = skip_pac_bti_at_func_start(m_doexecve_reg_param.do_execve_addr);
}

int PatchDoExecve::get_need_write_cap_cnt() {
	InitCredResult cred_result = m_init_cred_searcher.get_init_cred_result();
	return cred_result.cap_cnt;
}

/* ----------------------------------------------------------------------------
 * do_execve 入口 hook（Lite ROOT + Pro 通道 共存）
 *
 * code cave 布局（相对 hook_func_start_region.offset）：
 *   +0x00  ROOT_KEY[48]           ← root_key_start，由 patch_data 写入真实密钥
 *   +0x30  handler 入口            ← do_execve 首指令 B 到这里
 *          ... Lite ROOT / Pro 分发 ...
 *   +0xXX  restore 段              ← 恢复 callee-saved
 *   +0xXX  trampoline: 原始首指令 + B do_execve+4
 *
 * 两条成功路径最终都走 trampoline 回到 do_execve，让内核自己完成
 * getname/putname 生命周期并以 -ENOENT 返回（对端不检查 execve 返回值），
 * 因此不需要额外调用 putname，也没有 slab 泄漏。
 * -------------------------------------------------------------------------- */
size_t PatchDoExecve::patch_do_execve(const SymbolRegion& hook_func_start_region, size_t task_struct_cred_offset, size_t task_struct_seccomp_offset,
	const ProChannelParam& pro, std::vector<patch_bytes_data>& vec_out_patch_bytes_data) {

	size_t hook_func_start_addr = hook_func_start_region.offset;
	if (hook_func_start_addr == 0) return 0;
	std::cout << "Start hooking addr:  " << std::hex << hook_func_start_addr << std::endl << std::endl;
	if (is_huawei()) update_huawei_kti_calc_base(hook_func_start_addr);

	InitCredResult cred_result = m_init_cred_searcher.get_init_cred_result();
	int cap_cnt = get_need_write_cap_cnt();

	size_t hook_jump_back_addr = m_doexecve_reg_param.do_execve_addr + 4;
	char empty_root_key_buf[ROOT_KEY_LEN] = { 0 };
	const uint32_t fn_reg = m_doexecve_reg_param.do_execve_filename_reg;
	const bool pro_on = pro.enabled && pro.module_alloc != 0;
	const size_t suid_off = pro.cred_uid_offset + 8;
	const size_t sgid_off = pro.cred_uid_offset + 12;

	size_t restore_insn_offset = 0;
	size_t pro_entry_offset = 0;
	std::vector<uint8_t> bytes = assemble_aarch64([=, &restore_insn_offset, &pro_entry_offset](asmjit::a64::Assembler* a) {
		Label label_lite = a->newLabel();
		Label label_pro = a->newLabel();
		Label label_exit = a->newLabel();
		Label label_badkey = a->newLabel();
		Label label_cmp = a->newLabel();
		Label label_decode = a->newLabel();
		Label label_cmd_alloc = a->newLabel();
		Label label_cmd_write = a->newLabel();
		Label label_cmd_read = a->newLabel();
		Label label_cmd_exec = a->newLabel();
		Label label_cmd_set_ids = a->newLabel();
		Label label_set_result = a->newLabel();
		Label label_flush = a->newLabel();
		Label label_read_byte = a->newLabel();
		Label label_write_plain = a->newLabel();
		Label label_do_plain = a->newLabel();
		Label label_tr_done = a->newLabel();
		Label label_translate = a->newLabel();

		int key_start = a->offset();
		a->embed((const uint8_t*)empty_root_key_buf, sizeof(empty_root_key_buf));
		// 密钥后留 4 字节垫片：patch_data 会写入 length+1 字节（含 '\0'），
		// 48 字符密钥的 '\0' 正好落在垫片里，不会踩到 code 首条指令。
		static const uint8_t s_key_pad[4] = { 0, 0, 0, 0 };
		a->embed(s_key_pad, sizeof(s_key_pad));

		// 诊断格式串（放在 code 之前，永不执行）：stream 偏移 52，长度 20
		{
			char s_fmt[20] = "SKR %lx %lx %lx\n";
			a->embed((const uint8_t*)s_fmt, sizeof(s_fmt));
		}

		// ---------------- 入口 ----------------
		a->stp(x29, x30, ptr(sp).pre(-16));
		a->stp(x19, x20, ptr(sp).pre(-16));
		a->stp(x21, x22, ptr(sp).pre(-16));
		a->stp(x23, x24, ptr(sp).pre(-16));
		// do_execveat_common(fd, filename, argv, envp, flags) 的前 5 个参数要原样交回
		a->stp(x0, x1, ptr(sp).pre(-16));
		a->stp(x2, x3, ptr(sp).pre(-16));
		a->stp(x4, x5, ptr(sp).pre(-16));
		a->mov(x20, a64::x(fn_reg));                       // x20 = filename*（跨调用保存）
		a->mov(x11, Imm(uint64_t(-MAX_ERRNO)));
		a->cmp(x20, x11);
		a->b(CondCode::kCS, label_exit);                   // IS_ERR(filename) → 原路返回
		a->cbz(x20, label_exit);                           // filename == NULL 保护

		if (m_doexecve_reg_param.is_single_char_ptr) {
			a->mov(x11, x20);                              // 老内核直接给 char*
		} else {
			a->ldr(x11, ptr(x20));                         // struct filename->name
		}

		// ---------------- 48 字节密钥比对 ----------------
		{
			int key_offset = key_start - a->offset();
			aarch64_asm_adr_x(a, x12, key_offset);
		}
		a->mov(x13, Imm((uint64_t)ROOT_KEY_LEN));
		a->bind(label_cmp);
		a->ldrb(w14, ptr(x11).post(1));
		a->ldrb(w15, ptr(x12).post(1));
		a->cmp(w14, w15);
		a->b(CondCode::kNE, label_badkey);   // 密钥不匹配 → 打日志再走原路
		a->subs(x13, x13, Imm(1));
		a->b(CondCode::kNE, label_cmp);

		// x11 现在指向 name + 48：Lite 为 '\0'，Pro 为 mask 首字节（1 或 2）
		a->ldrb(w14, ptr(x11));
		if (pro_on) {
			a->cbz(w14, label_lite);
			a->b(label_pro);
		} else {
			a->cbnz(w14, label_exit);
		}

		// ---------------- Lite：密钥完全匹配 → 直接提权 ----------------
		a->bind(label_lite);
		emit_get_current(a, x12);
		a->ldr(x14, ptr(x12, task_struct_cred_offset));
		a->add(x14, x14, Imm(cred_result.atomic_usage_size));
		a->str(xzr, ptr(x14).post(8));
		a->str(xzr, ptr(x14).post(8));
		a->str(xzr, ptr(x14).post(8));
		a->str(xzr, ptr(x14).post(8));
		a->str(wzr, ptr(x14).post(cred_result.securebits_size));
		a->mov(x13, Imm(cred_result.cap_ability_max));
		a->stp(x13, x13, ptr(x14).post(16));
		a->stp(x13, x13, ptr(x14).post(16));
		if (cap_cnt >= 5) {
			a->str(x13, ptr(x14).post(8));
		}
		a->mov(x15, Imm((uint64_t)1ULL << TIF_SECCOMP));
		if (is_CONFIG_THREAD_INFO_IN_TASK()) {
			a->ldaxr(x14, ptr(x12, offsetof(thread_info, flags)));
			a->bic(x14, x14, x15);
			a->stlxr(x15, x14, ptr(x12, offsetof(thread_info, flags)));
		} else if (is_CURRENT_FROM_SP_EL0_THREAD_INFO()) {
			uint32_t sp_el0_id = SysReg::encode(3, 0, 4, 1, 0);
			a->mrs(x13, sp_el0_id);
			emit_huawei_kti_add(a, x13);
			a->ldaxr(x14, ptr(x13, offsetof(thread_info, flags)));
			a->bic(x14, x14, x15);
			a->stlxr(x15, x14, ptr(x13, offsetof(thread_info, flags)));
		} else {
			a->mov(x13, sp);
			a->and_(x13, x13, Imm((uint64_t)~(THREAD_SIZE - 1)));
			a->ldaxr(x14, ptr(x13, offsetof(thread_info, flags)));
			a->bic(x14, x14, x15);
			a->stlxr(x15, x14, ptr(x13, offsetof(thread_info, flags)));
		}
		a->str(wzr, ptr(x12, task_struct_seccomp_offset));
		a->b(label_exit);

		if (pro_on) {
			// ---------------- Pro：五条内核命令 ----------------
			a->bind(label_pro);
			pro_entry_offset = a->offset();

			// x19 = KASLR 偏移（运行时地址 - 镜像内偏移）
			{
				size_t adr_off = a->offset();
				pro_emit_raw_insn(a, 0x10000000u | 19u);  // ADR x19, #0 → x19 = 本指令运行时地址
				aarch64_asm_mov_x(a, x15, (uint64_t)(hook_func_start_addr + adr_off));
				a->sub(x19, x19, x15);
			}

			// x21 = req（name + 48 + 18），x11 = mask
			a->add(x21, x11, Imm(PRO_MASK_LEN));

			// 还原 req：req[i] += mask[i]
			a->mov(x13, Imm((uint64_t)PRO_MASK_LEN));
			a->bind(label_decode);
			a->ldrb(w14, ptr(x11).post(1));
			a->ldrb(w15, ptr(x21));
			a->add(w15, w15, w14);
			a->strb(w15, ptr(x21).post(1));
			a->subs(x13, x13, Imm(1));
			a->b(CondCode::kNE, label_decode);
			a->sub(x21, x21, Imm(PRO_REQ_LEN));

			// 分发 cmd
			if (pro.printk) {
				int fmt_off = 52 - a->offset();
				aarch64_asm_adr_x(a, x0, fmt_off);
				a->ldrb(w1, ptr(x21));
				a->ldr(x2, ptr(x21, PRO_OFF_ADDR));
				a->ldr(w3, ptr(x21, PRO_OFF_SIZE));
				aarch64_asm_mov_x(a, x17, (uint64_t)pro.printk);
				a->add(x17, x19, x17);
				a->blr(x17);
			}
			a->ldrb(w14, ptr(x21));
			a->cmp(w14, Imm(PRO_CMD_ALLOC));    a->b(CondCode::kEQ, label_cmd_alloc);
			a->cmp(w14, Imm(PRO_CMD_WRITE));    a->b(CondCode::kEQ, label_cmd_write);
			a->cmp(w14, Imm(PRO_CMD_READ));     a->b(CondCode::kEQ, label_cmd_read);
			a->cmp(w14, Imm(PRO_CMD_EXEC));     a->b(CondCode::kEQ, label_cmd_exec);
			a->cmp(w14, Imm(PRO_CMD_SET_IDS));  a->b(CondCode::kEQ, label_cmd_set_ids);
			a->b(label_exit);

			// 0x30：先把 .init.text 改成可写（App 的 hook stub 要写这段），再 module_alloc(size)
			a->bind(label_cmd_alloc);
			aarch64_asm_mov_x(a, x17, (uint64_t)pro.module_alloc);
			a->add(x17, x19, x17);
			a->ldr(w0, ptr(x21, PRO_OFF_SIZE));
			a->blr(x17);
			a->b(label_set_result);

			// 0x31：写 1 字节。落在内核镜像段时走线性别名（执行映射是 RO+PXN，别名是 RW）
			a->bind(label_cmd_write);
			a->ldr(x15, ptr(x21, PRO_OFF_ADDR));
			a->ldrb(w10, ptr(x21, PRO_OFF_ARG));
			if (pro.kimage_voffset && pro.memstart_addr && pro.lin_base && pro.image_size) {
				a->sub(x16, x15, x19);                       // off = addr - slide
				aarch64_asm_mov_x(a, x17, (uint64_t)pro.image_size);
				a->cmp(x16, x17);
				a->b(CondCode::kHS, label_write_plain);     // 不在镜像段 → 直接写
				aarch64_asm_mov_x(a, x13, (uint64_t)pro.kimage_voffset);
				a->add(x13, x19, x13);
				a->ldr(x13, ptr(x13));                      // kimage_voffset 值
				a->sub(x16, x15, x13);                      // phys
				aarch64_asm_mov_x(a, x14, (uint64_t)pro.memstart_addr);
				a->add(x14, x19, x14);
				a->ldr(x14, ptr(x14));                      // memstart_addr 值
				a->sub(x16, x16, x14);                      // phys - memstart
				aarch64_asm_mov_x(a, x14, (uint64_t)pro.lin_base);
				a->orr(x16, x16, x14);                      // linear alias VA
				a->strb(w10, ptr(x16));
				pro_emit_dc_cvau(a, 15);                    // 刷 D-cache（执行地址）
				pro_emit_ic_ivau(a, 15);                    // 刷 I-cache
				pro_emit_dsb_ish(a);
				pro_emit_isb(a);
				a->b(label_exit);
				a->bind(label_write_plain);
			a->bl(label_translate);                     // x15 = 真实可写地址（野线性别名会被反推）
			a->strb(w10, ptr(x15));
			a->b(label_exit);
			}

			// 0x32：读 1 字节（addr == 0 时返回 KASLR slide，供本机诊断用）
			a->bind(label_cmd_read);
			a->ldr(x15, ptr(x21, PRO_OFF_ADDR));
			a->cbnz(x15, label_read_byte);
			a->mov(x0, x19);
			a->b(label_set_result);
			a->bind(label_read_byte);

			a->ldrb(w0, ptr(x15));
			a->b(label_set_result);

			// 0x33：刷新 I-cache 后执行
			a->bind(label_cmd_exec);
			a->ldr(x22, ptr(x21, PRO_OFF_ADDR));
			a->ldr(w14, ptr(x21, PRO_OFF_SIZE));
			a->mov(x15, x22);
			a->add(x16, x22, x14);
			a->bind(label_flush);
			pro_emit_dc_cvau(a, 15);
			pro_emit_ic_ivau(a, 15);
			a->add(x15, x15, Imm(64));
			a->cmp(x15, x16);
			a->b(CondCode::kLO, label_flush);
			pro_emit_dsb_ish(a);
			pro_emit_isb(a);
			if (pro.exec_mode == 0) {
				a->b(label_exit);   // 完全禁用执行
			} else {
				if (pro.exec_mode == 2) {
					// 仅 uid==0 的调用者执行（App 是 u0_a15x，会被跳过；探针 Lite 提权后可用）
					Label lbl_do_exec = a->newLabel();
					emit_get_current(a, x12);
					a->ldr(x12, ptr(x12, task_struct_cred_offset));
					a->ldr(w12, ptr(x12, suid_off - 8));   // cred->uid
					a->cbz(w12, lbl_do_exec);
					a->b(label_exit);
					a->bind(lbl_do_exec);
				}
				// 入口 ABI（按模块反汇编推定）：x11 = 可读保存区，x17 = 结果输出指针
				a->mov(x11, x21);
				a->mov(x17, x21);
				if (pro.blr_off_out) *pro.blr_off_out = a->offset();
				a->blr(x22);
				a->b(label_set_result);
			}
			// 0x34：设置 cred->suid / cred->sgid（对端 guard 还原用）
			a->bind(label_cmd_set_ids);
			a->ldr(x15, ptr(x21, PRO_OFF_ADDR));
			emit_get_current(a, x12);
			a->ldr(x12, ptr(x12, task_struct_cred_offset));
			a->str(w15, ptr(x12, suid_off));
			a->lsr(x15, x15, Imm(32));
			a->str(w15, ptr(x12, sgid_off));
			a->b(label_exit);

			// 结果回写：cred->suid = 低 32 位，cred->sgid = 高 32 位
			a->bind(label_set_result);
			a->mov(x23, x0);
			a->mov(x15, x23);
			emit_get_current(a, x12);
			a->ldr(x12, ptr(x12, task_struct_cred_offset));
			a->str(w15, ptr(x12, suid_off));
			a->lsr(x15, x15, Imm(32));
			a->str(w15, ptr(x12, sgid_off));
		}

		// ---------------- 线性别名反向翻译子程序：入口 x15 = 地址，出口 x15 = 真实地址 ----------------
		a->bind(label_translate);
		{
			aarch64_asm_mov_x(a, x17, 0xffffffc000000000ULL);
			a->cmp(x15, x17);
			a->b(CondCode::kLO, label_tr_done);
			a->sub(x16, x15, x17);                     // 线性偏移
			aarch64_asm_mov_x(a, x17, 0x80000000ULL);  // 2 GiB
			a->cmp(x16, x17);
			a->b(CondCode::kLO, label_tr_done);
			// 反向翻译：App 用 (va - kimage_voffset) | PAGE_OFFSET 造别名，逆运算即 va = off + kvo
			aarch64_asm_mov_x(a, x13, (uint64_t)pro.kimage_voffset);
			a->add(x13, x19, x13);
			a->ldr(x14, ptr(x13));
			a->add(x15, x16, x14);
		}
		a->bind(label_tr_done);
		pro_emit_raw_insn(a, 0xD65F03C0u);

		// ---------------- 恢复 + trampoline ----------------
		a->bind(label_exit);
		a->ldp(x4, x5, ptr(sp).post(16));
		a->ldp(x2, x3, ptr(sp).post(16));
		a->ldp(x0, x1, ptr(sp).post(16));
		a->ldp(x23, x24, ptr(sp).post(16));
		a->ldp(x21, x22, ptr(sp).post(16));
		a->ldp(x19, x20, ptr(sp).post(16));
		a->ldp(x29, x30, ptr(sp).post(16));
		restore_insn_offset = a->offset();
		a->mov(x0, x0);   // 占位：稍后写入 do_execve 原始首指令
		aarch64_asm_b(a, (int32_t)(hook_jump_back_addr - (hook_func_start_addr + a->offset())));

		// ---------------- 密钥不匹配：直接原路返回（诊断日志已移除，腾空间给别名反向翻译） ----------------
		a->bind(label_badkey);
		a->b(label_exit);
		std::cout << print_aarch64_asm(a) << std::endl;
	});
	if (bytes.size() == 0) return 0;
	uint32_t orig_insn = 0;
	std::memcpy(&orig_insn, m_file_buf.data() + m_doexecve_reg_param.do_execve_addr, sizeof(orig_insn));
	std::memcpy(bytes.data() + restore_insn_offset, &orig_insn, sizeof(orig_insn));
	std::string str_bytes = bytes2hex((const unsigned char*)bytes.data(), bytes.size());
	size_t shellcode_size = bytes.size();

	std::cout << "ROOT_KEY_LEN:" << std::dec << ROOT_KEY_LEN
		<< "  pro_channel:" << (pro_on ? "on" : "off")
		<< "  module_alloc:" << std::hex << pro.module_alloc
		<< "  cred_uid_offset:" << std::dec << pro.cred_uid_offset
		<< "  suid_off:" << suid_off << " sgid_off:" << sgid_off << std::endl;
	std::cout << "handler size:" << std::dec << shellcode_size << " bytes (code region size:"
		<< hook_func_start_region.size << ")" << std::endl;
	if (pro_on) std::cout << "pro entry offset in handler: 0x" << std::hex << pro_entry_offset << std::dec << std::endl;

	if (shellcode_size > hook_func_start_region.size) {
		std::cout << "[发生错误] patch_do_execve failed: not enough kernel space." << std::endl;
		return 0;
	}

	vec_out_patch_bytes_data.push_back({ str_bytes, hook_func_start_addr });
	patch_jump(m_doexecve_reg_param.do_execve_addr, hook_func_start_addr + sizeof(empty_root_key_buf) + 4 + 20, vec_out_patch_bytes_data);
	return shellcode_size;
}





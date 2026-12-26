// license:BSD-3-Clause
// copyright-holders:Ville Linde
// stack is LIFO and is 8 levels deep, there is no stackpointer on the real chip
void C5xCore::PUSH_STACK(uint16_t pc)
{
	m_pcstack_ptr = (m_pcstack_ptr - 1) & 7;
	m_pcstack[m_pcstack_ptr] = pc;
}

uint16_t C5xCore::POP_STACK()
{
	uint16_t pc = m_pcstack[m_pcstack_ptr];
	m_pcstack_ptr = (m_pcstack_ptr + 1) & 7;
	m_pcstack[(m_pcstack_ptr + 7) & 7] = m_pcstack[(m_pcstack_ptr + 6) & 7];
	return pc;
}

int32_t C5xCore::SUB(uint32_t a, uint32_t b, bool shift16)
{
	uint32_t res = a - b;

	if (shift16)
	{
		// C is cleared if borrow was generated, otherwise unaffected
		if (a < res) m_st1.c = 0;
	}
	else
	{
		// C is cleared if borrow was generated
		m_st1.c = (a < res) ? 0 : 1;
	}

	// check overflow
	if ((a ^ b) & (a ^ res) & 0x80000000)
	{
		if (m_st0.ovm)  // overflow saturation mode
		{
			res = (int32_t(res) < 0) ? 0x7fffffff : 0x80000000;
		}

		// set OV, this is a sticky flag
		m_st0.ov = 1;
	}

	return (int32_t)(res);
}

int32_t C5xCore::ADD(uint32_t a, uint32_t b, bool shift16)
{
	uint32_t res = a + b;

	if (shift16)
	{
		// C is set if carry was generated, otherwise unaffected
		if (a > res) m_st1.c = 1;
	}
	else
	{
		// C is set if carry was generated
		m_st1.c = (a > res) ? 1 : 0;
	}

	// check overflow
	if ((a ^ res) & (b ^ res) & 0x80000000)
	{
		if (m_st0.ovm)  // overflow saturation mode
		{
			res = ((int32_t)(res) < 0) ? 0x7fffffff : 0x80000000;
		}

		// set OV, this is a sticky flag
		m_st0.ov = 1;
	}

	return (int32_t)(res);
}


inline __attribute__((always_inline)) void C5xCore::UPDATE_AR(int ar, int step)
{
	// A circular buffer's register wraps to its start when it is at its end
	// (only == is checked); the datapump's filter loops run with one enabled.
	// The board mirrors ARAU updates of AR0 with NDX clear, as well as LAR.
	// Memory-mapped writes (SAMM AR0) do not have this side effect.
	const unsigned cbcr = m_cbcr;
	if ((cbcr & 0x08) && unsigned(ar) == (cbcr & 7))
		m_ar[ar] = m_ar[ar] == m_cber1 ? m_cbsr1 : uint16_t(m_ar[ar] + step);
	else if ((cbcr & 0x80) && unsigned(ar) == ((cbcr >> 4) & 7))
		m_ar[ar] = m_ar[ar] == m_cber2 ? m_cbsr2 : uint16_t(m_ar[ar] + step);
	else
		m_ar[ar] += step;
	if (ar == 0 && !m_pmst.ndx) m_arcr = m_indx = m_ar[0];
}

inline __attribute__((always_inline)) void C5xCore::UPDATE_ARP(int nar)
{
	m_st1.arb = m_st0.arp;
	m_st0.arp = nar;
}

// The addressing modes that are not *, *+ and *- (GET_ADDRESS has those).
uint16_t C5xCore::indirect_address_rare(uint16_t ea, int arp, int nar)
{
	{
		auto reverse16 = [](uint16_t value) {
			value = uint16_t((value >> 8) | (value << 8));
			value = uint16_t(((value & 0xf0f0) >> 4) | ((value & 0x0f0f) << 4));
			value = uint16_t(((value & 0xcccc) >> 2) | ((value & 0x3333) << 2));
			return uint16_t(((value & 0xaaaa) >> 1) | ((value & 0x5555) << 1));
		};
		auto reverse_add = [&](bool subtract) {
			uint16_t left = reverse16(m_ar[arp]);
			uint16_t right = reverse16(m_indx);
			m_ar[arp] = reverse16(uint16_t(subtract ? left - right : left + right));
			if (arp == 0 && !m_pmst.ndx) m_arcr = m_indx = m_ar[0];
		};

		switch ((m_op >> 3) & 0xf)
		{
			case 0x0:   // *            (no operation)
			{
				break;
			}
			case 0x1:   // *, ARn       (NAR -> ARP)
			{
				UPDATE_ARP(nar);
				break;
			}
			case 0x2:   // *-           ((CurrentAR)-1 -> CurrentAR)
			{
				UPDATE_AR(arp, -1);
				break;
			}
			case 0x3:   // *-, ARn      ((CurrentAR)-1 -> CurrentAR, NAR -> ARP)
			{
				UPDATE_AR(arp, -1);
				UPDATE_ARP(nar);
				break;
			}
			case 0x4:   // *+           ((CurrentAR)+1 -> CurrentAR)
			{
				UPDATE_AR(arp, 1);
				break;
			}
			case 0x5:   // *+, ARn      ((CurrentAR)+1 -> CurrentAR, NAR -> ARP)
			{
				UPDATE_AR(arp, 1);
				UPDATE_ARP(nar);
				break;
			}
			case 0x6:   // *BR0-        reverse-carry subtract INDX
			{
				reverse_add(true);
				break;
			}
			case 0x7:   // *BR0-, ARn
			{
				reverse_add(true);
				UPDATE_ARP(nar);
				break;
			}
			// The ARU field is bits 6-4 and bit 3 selects the ARP update, so
			// 100 lands here: reverse-carry subtract, the bit-reversed
			// addressing an FFT walks its butterflies with. The service
			// overlay reaches it at program 0xe581 once the serial port
			// answers its transmit-ready poll, which is why nothing had
			// needed it before.
			case 0x8:   // *BR0-        reverse-carry subtract INDX
			{
				reverse_add(true);
				break;
			}
			case 0x9:   // *BR0-, ARn
			{
				reverse_add(true);
				UPDATE_ARP(nar);
				break;
			}
			case 0xa:   // *0-          ((CurrentAR) - INDX)
			{
				UPDATE_AR(arp, -m_indx);
				break;
			}
			case 0xb:   // *0-, ARn     ((CurrentAR) - INDX -> CurrentAR, NAR -> ARP)
			{
				UPDATE_AR(arp, -m_indx);
				UPDATE_ARP(nar);
				break;
			}
			case 0xc:   // *0+          ((CurrentAR) + INDX -> CurrentAR)
			{
				UPDATE_AR(arp, m_indx);
				break;
			}
			case 0xd:   // *0+, ARn     ((CurrentAR) + INDX -> CurrentAR, NAR -> ARP)
			{
				UPDATE_AR(arp, m_indx);
				UPDATE_ARP(nar);
				break;
			}
			case 0xe:   // *BR0+        reverse-carry add INDX
			{
				reverse_add(false);
				break;
			}
			case 0xf:   // *BR0+, ARn
			{
				reverse_add(false);
				UPDATE_ARP(nar);
				break;
			}

			default:    fatalerror("TMS320C5x: GET_ADDRESS: unimplemented indirect addressing mode %d at %04X (%04X)\n", (m_op >> 3) & 0xf, m_pc, m_op);
		}

		return ea;
	}
}

inline __attribute__((always_inline)) uint16_t C5xCore::GET_ADDRESS()
{
	if (!(m_op & 0x80))     // Direct Addressing
		return m_st0.dp | (m_op & 0x7f);
	// Indirect Addressing: *, *+ and *- with or without a new ARP are most of
	// what runs.
	const int arp = m_st0.arp;
	const uint16_t ea = m_ar[arp];
	const unsigned mode = (m_op >> 3) & 0xf;
	if (__builtin_expect(mode >= 6, 0))
		return indirect_address_rare(ea, arp, m_op & 0x7);
	if (mode >= 2) UPDATE_AR(arp, mode < 4 ? -1 : 1);
	if (mode & 1) UPDATE_ARP(m_op & 0x7);
	return ea;
}

bool C5xCore::GET_ZLVC_CONDITION(int zlvc, int zlvc_mask)
{
	if (zlvc_mask & 0x2)            // OV-bit
	{
		if ((zlvc & 0x2) && m_st0.ov == 0)          // OV
			return false;
		if (((zlvc & 0x2) == 0) && m_st0.ov != 0)   // NOV
			return false;
	}
	if (zlvc_mask & 0x1)            // C-bit
	{
		if ((zlvc & 0x1) && m_st1.c == 0)           // C
			return false;
		if (((zlvc & 0x1) == 0) && m_st1.c != 0)        // NC
			return false;
	}

	switch ((zlvc_mask & 0xc) | ((zlvc >> 2) & 0x3))
	{
		case 0x00: break;                                           // MZ=0, ML=0, Z=0, L=0
		case 0x01: break;                                           // MZ=0, ML=0, Z=0, L=1
		case 0x02: break;                                           // MZ=0, ML=0, Z=1, L=0
		case 0x03: break;                                           // MZ=0, ML=0, Z=1, L=1
		case 0x04: if ((int32_t)(m_acc) <= 0) return false; break;        // MZ=0, ML=1, Z=0, L=0  (GT)
		case 0x05: if ((int32_t)(m_acc) >= 0) return false; break;        // MZ=0, ML=1, Z=0, L=1  (LT)
		case 0x06: if ((int32_t)(m_acc) <= 0) return false; break;        // MZ=0, ML=1, Z=1, L=0  (GT)
		case 0x07: if ((int32_t)(m_acc) >= 0) return false; break;        // MZ=0, ML=1, Z=1, L=1  (LT)
		case 0x08: if ((int32_t)(m_acc) == 0) return false; break;        // MZ=1, ML=0, Z=0, L=0  (NEQ)
		case 0x09: if ((int32_t)(m_acc) == 0) return false; break;        // MZ=1, ML=0, Z=0, L=1  (NEQ)
		case 0x0a: if ((int32_t)(m_acc) != 0) return false; break;        // MZ=1, ML=0, Z=1, L=0  (EQ)
		case 0x0b: if ((int32_t)(m_acc) != 0) return false; break;        // MZ=1, ML=0, Z=1, L=1  (EQ)
		case 0x0c: if ((int32_t)(m_acc) <= 0) return false; break;        // MZ=1, ML=1, Z=0, L=0  (GT)
		case 0x0d: if ((int32_t)(m_acc) >= 0) return false; break;        // MZ=1, ML=1, Z=0, L=1  (LT)
		case 0x0e: if ((int32_t)(m_acc) < 0) return false;     break;     // MZ=1, ML=1, Z=1, L=0  (GEQ)
		case 0x0f: if ((int32_t)(m_acc) > 0) return false;     break;     // MZ=1, ML=1, Z=1, L=1  (LEQ)
	}
	return true;
}

bool C5xCore::GET_TP_CONDITION(int tp)
{
	switch (tp)
	{
		case 0:     // BIO pin low
			return m_bio_low;

		case 1:     // TC == 1
			return m_st1.tc != 0;

		case 2:     // TC == 0
			return m_st1.tc == 0;

		case 3:
			return true;
	}
	return true;
}

int32_t C5xCore::PREG_PSCALER(int32_t preg)
{
	switch (m_st1.pm & 3)
	{
		case 0:     // No shift
		{
			return preg;
		}
		case 1:     // Left-shifted 1 bit, LSB zero-filled
		{
			return int32_t(uint32_t(preg) << 1);
		}
		case 2:     // Left-shifted 4 bits, 4 LSBs zero-filled
		{
			return int32_t(uint32_t(preg) << 4);
		}
		case 3:     // Right-shifted 6 bits, sign-extended, 6 LSBs lost
		{
			return (int32_t)(preg >> 6);
		}
	}
	return 0;
}



void C5xCore::op_invalid()
{
	fatalerror("TMS320C5x: invalid op at %08X\n", m_pc-1);
}

/*****************************************************************************/

void C5xCore::op_abs()
{
	// SPRU056D ABS: 0 -> C always; 8000 0000h sets OV and saturates under OVM.
	m_st1.c = 0;
	if (m_acc < 0) {
		if (uint32_t(m_acc) == 0x80000000U) {
			m_st0.ov = 1;
			m_acc = m_st0.ovm ? 0x7fffffff : int32_t(0x80000000U);
		} else {
			m_acc = -m_acc;
		}
	}
	CYCLES(1);
}

void C5xCore::op_adcb()
{
	// ACC + ACCB + C as one sum: folding C into ACCB first wraps FFFFFFFF+1
	// to zero and loses the carry out.
	const uint32_t acc = uint32_t(m_acc), accb = uint32_t(m_accb), c = m_st1.c & 1;
	const uint64_t sum = uint64_t(acc) + accb + c;
	uint32_t res = uint32_t(sum);
	m_st1.c = (sum >> 32) & 1;
	const int64_t exact = int64_t(int32_t(acc)) + int32_t(accb) + c;
	if (exact != int32_t(res))
	{
		if (m_st0.ovm) res = exact < 0 ? 0x80000000u : 0x7fffffffu;
		m_st0.ov = 1;
	}
	m_acc = int32_t(res);
	CYCLES(1);
}

void C5xCore::op_add_mem()
{
	int32_t d;
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);
	int shift = (m_op >> 8) & 0xf;

	if (m_st1.sxm)
	{
		d = int32_t(uint32_t(int32_t(int16_t(data))) << shift);
	}
	else
	{
		d = (uint32_t)(uint16_t)(data) << shift;
	}

	m_acc = ADD(m_acc, d, false);

	CYCLES(1);
}

void C5xCore::op_add_simm()
{
	uint16_t imm = m_op & 0xff;

	m_acc = ADD(m_acc, imm, false);

	CYCLES(1);
}

void C5xCore::op_add_limm()
{
	int32_t d;
	uint16_t imm = ROPCODE();
	int shift = m_op & 0xf;

	if (m_st1.sxm)
	{
		d = int32_t(uint32_t(int32_t(int16_t(imm))) << shift);
	}
	else
	{
		d = (uint32_t)(uint16_t)(imm) << shift;
	}

	m_acc = ADD(m_acc, d, false);

	CYCLES(2);
}

void C5xCore::op_add_s16_mem()
{
	uint16_t ea = GET_ADDRESS();
	uint32_t data = DM_READ16(ea) << 16;

	m_acc = ADD(m_acc, data, true);

	CYCLES(1);
}

void C5xCore::op_addb()
{
	m_acc = ADD(m_acc, m_accb, false);

	CYCLES(1);
}

void C5xCore::op_addc()
{
	uint32_t value = DM_READ16(GET_ADDRESS());
	m_acc = ADD(uint32_t(m_acc), value + (m_st1.c ? 1u : 0u), false);
	CYCLES(1);
}

void C5xCore::op_adds()
{
	m_acc = ADD(uint32_t(m_acc), DM_READ16(GET_ADDRESS()), false);
	CYCLES(1);
}

void C5xCore::op_addt()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	uint32_t value = m_st1.sxm ? uint32_t(int32_t(int16_t(data))) : uint32_t(data);
	m_acc = ADD(uint32_t(m_acc), value << (m_treg1 & 0xf), false);
	CYCLES(1);
}

void C5xCore::op_and_mem()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_acc &= (uint32_t)(data);

	CYCLES(1);
}

void C5xCore::op_and_limm()
{
	uint32_t imm = ROPCODE();
	int shift = m_op & 0xf;

	m_acc &= imm << shift;

	CYCLES(2);
}

void C5xCore::op_and_s16_limm()
{
	uint16_t imm = ROPCODE();
	m_acc &= uint32_t(imm) << 16;
	CYCLES(2);
}

void C5xCore::op_andb()
{
	m_acc &= m_accb;
	CYCLES(1);
}

void C5xCore::op_bsar()
{
	int shift = (m_op & 0xf) + 1;

	if (m_st1.sxm)
	{
		m_acc = (int32_t)(m_acc) >> shift;
	}
	else
	{
		m_acc = (uint32_t)(m_acc) >> shift;
	}

	CYCLES(1);
}

void C5xCore::op_cmpl()
{
	m_acc = ~(uint32_t)(m_acc);

	CYCLES(1);
}

void C5xCore::op_crgt()
{
	if (m_acc >= m_accb)
	{
		m_accb = m_acc;
		m_st1.c = 1;
	}
	else
	{
		m_acc = m_accb;
		m_st1.c = 0;
	}

	CYCLES(1);
}

void C5xCore::op_crlt()
{
	if (m_acc >= m_accb)
	{
		m_acc = m_accb;
		m_st1.c = 0;
	}
	else
	{
		m_accb = m_acc;
		m_st1.c = 1;
	}

	CYCLES(1);
}

void C5xCore::op_exar()
{
	int32_t tmp = m_acc;
	m_acc = m_accb;
	m_accb = tmp;

	CYCLES(1);
}

void C5xCore::op_lacb()
{
	m_acc = m_accb;

	CYCLES(1);
}

void C5xCore::op_lacc_mem()
{
	int shift = (m_op >> 8) & 0xf;
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	if (m_st1.sxm)
	{
		m_acc = int32_t(uint32_t(int32_t(int16_t(data))) << shift);
	}
	else
	{
		m_acc = (uint32_t)(uint16_t)(data) << shift;
	}

	CYCLES(1);
}

void C5xCore::op_lacc_limm()
{
	uint16_t imm = ROPCODE();
	int shift = m_op & 0xf;

	if (m_st1.sxm)
	{
		m_acc = int32_t(uint32_t(int32_t(int16_t(imm))) << shift);
	}
	else
	{
		m_acc = (uint32_t)(uint16_t)(imm) << shift;
	}

	CYCLES(2);
}

void C5xCore::op_lacc_s16_mem()
{
	uint16_t ea = GET_ADDRESS();
	m_acc = DM_READ16(ea) << 16;

	CYCLES(1);
}

void C5xCore::op_lacl_simm()
{
	m_acc = m_op & 0xff;

	CYCLES(1);
}

void C5xCore::op_lacl_mem()
{
	uint16_t ea = GET_ADDRESS();
	m_acc = DM_READ16(ea) & 0xffff;

	CYCLES(1);
}

void C5xCore::op_lact()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	unsigned shift = m_treg1 & 0xf;
	uint32_t value = m_st1.sxm ? uint32_t(int32_t(int16_t(data))) : uint32_t(data);
	m_acc = int32_t(value << shift);
	CYCLES(1);
}

void C5xCore::op_lamm()
{
	uint16_t ea = GET_ADDRESS() & 0x7f;
	m_acc = DM_READ16(ea) & 0xffff;

	CYCLES(1);
}

void C5xCore::op_neg()
{
	if ((uint32_t)(m_acc) == 0x80000000)
	{
		m_st0.ov = 1;
		m_st1.c = 0;
		m_acc = (m_st0.ovm) ? 0x7fffffff : 0x80000000;
	}
	else
	{
		m_acc = 0 - (uint32_t)(m_acc);
		m_st1.c = (m_acc == 0) ? 1 : 0;
	}

	CYCLES(1);
}

void C5xCore::op_norm()
{
	// Normalize one bit per execution. If bits 31 and 30 differ ACC is
	// already normalized; otherwise shift left and apply the encoded ARU
	// operation so a repeated NORM can count the shifts in an auxiliary
	// register.
	uint32_t acc = uint32_t(m_acc);
	m_st1.tc = acc == 0 || (((acc >> 31) ^ (acc >> 30)) & 1);
	if (!m_st1.tc) {
		m_acc = int32_t(acc << 1);
		GET_ADDRESS();
	}
	CYCLES(1);
}

void C5xCore::op_or_mem()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_acc |= (uint32_t)(data);

	CYCLES(1);
}

void C5xCore::op_or_limm()
{
	uint32_t imm = ROPCODE();
	int shift = m_op & 0xf;

	m_acc |= imm << shift;

	CYCLES(2);
}

void C5xCore::op_or_s16_limm()
{
	uint16_t imm = ROPCODE();
	m_acc |= uint32_t(imm) << 16;
	CYCLES(2);
}

void C5xCore::op_orb()
{
	m_acc |= m_accb;

	CYCLES(1);
}

void C5xCore::op_rol()
{
	uint32_t value = uint32_t(m_acc);
	uint32_t carry = m_st1.c & 1;
	m_st1.c = (value >> 31) & 1;
	m_acc = int32_t((value << 1) | carry);
	CYCLES(1);
}

void C5xCore::op_rolb()
{
	uint32_t acc = m_acc;
	uint32_t accb = m_accb;
	uint32_t c = m_st1.c & 1;

	m_acc = (acc << 1) | ((accb >> 31) & 1);
	m_accb = (accb << 1) | c;
	m_st1.c = (acc >> 31) & 1;

	CYCLES(1);
}

void C5xCore::op_ror()
{
	uint32_t value = uint32_t(m_acc);
	uint32_t carry = m_st1.c & 1;
	m_st1.c = value & 1;
	m_acc = int32_t((value >> 1) | (carry << 31));
	CYCLES(1);
}

void C5xCore::op_rorb()
{
	uint32_t acc = uint32_t(m_acc), accb = uint32_t(m_accb), carry = m_st1.c & 1;
	m_accb = int32_t((accb >> 1) | ((acc & 1) << 31));
	m_acc = int32_t((acc >> 1) | (carry << 31));
	m_st1.c = accb & 1;
	CYCLES(1);
}

void C5xCore::op_sacb()
{
	m_accb = m_acc;

	CYCLES(1);
}

void C5xCore::op_sach()
{
	uint16_t ea = GET_ADDRESS();
	int shift = (m_op >> 8) & 0x7;

	DM_WRITE16(ea, uint16_t((uint32_t(m_acc) << shift) >> 16));
	CYCLES(1);
}

void C5xCore::op_sacl()
{
	uint16_t ea = GET_ADDRESS();
	int shift = (m_op >> 8) & 0x7;

	DM_WRITE16(ea, uint16_t(uint32_t(m_acc) << shift));
	CYCLES(1);
}

void C5xCore::op_samm()
{
	uint16_t ea = GET_ADDRESS();
	ea &= 0x7f;

	DM_WRITE16(ea, (uint16_t)(m_acc));
	CYCLES(1);
}

// SPRU056D 6-229: right by 16 if TREG1 bit 4 is set, otherwise untouched;
// SXM picks the fill, and neither C nor OV is affected. SATL supplies the
// 0-15 half of the same 0-31 bit shift.
void C5xCore::op_sath()
{
	if (m_treg1 & 0x10)
	{
		if (m_st1.sxm)
			m_acc = (int32_t)(m_acc) >> 16;
		else
			m_acc = (uint32_t)(m_acc) >> 16;
	}
	CYCLES(1);
}

void C5xCore::op_satl()
{
	int count = m_treg1 & 0xf;
	if (m_st1.sxm)
	{
		m_acc = (int32_t)(m_acc) >> count;
	}
	else
	{
		m_acc = (uint32_t)(m_acc) >> count;
	}

	CYCLES(1);
}

void C5xCore::op_sbb()
{
	uint32_t res = uint32_t(m_acc) - uint32_t(m_accb);

	// C is cleared if borrow was generated
	m_st1.c = ((uint32_t)(m_acc) < res) ? 0 : 1;

	m_acc = res;

	CYCLES(1);
}

void C5xCore::op_sbbb()
{
	// Like SBB this affects C only: no OV and no saturation under OVM.
	const uint32_t acc = uint32_t(m_acc), accb = uint32_t(m_accb);
	const uint64_t subtrahend = uint64_t(accb) + (m_st1.c ? 0u : 1u);
	m_st1.c = uint64_t(acc) >= subtrahend ? 1 : 0;
	m_acc = int32_t(uint32_t(uint64_t(acc) - subtrahend));
	CYCLES(1);
}

void C5xCore::op_sfl()
{
	m_st1.c = (m_acc >> 31) & 1;
	m_acc = int32_t(uint32_t(m_acc) << 1);

	CYCLES(1);
}

void C5xCore::op_sflb()
{
	uint32_t acc = m_acc;
	uint32_t accb = m_accb;

	m_acc = (acc << 1) | ((accb >> 31) & 1);
	m_accb = (accb << 1);
	m_st1.c = (acc >> 31) & 1;

	CYCLES(1);
}

void C5xCore::op_sfr()
{
	m_st1.c = m_acc & 1;

	if (m_st1.sxm)
	{
		m_acc = (int32_t)(m_acc) >> 1;
	}
	else
	{
		m_acc = (uint32_t)(m_acc) >> 1;
	}

	CYCLES(1);
}

void C5xCore::op_sfrb()
{
	// The mirror of op_sflb: ACC:ACCB shifts right as one 64-bit value, so
	// ACC's LSB becomes ACCB's MSB and the bit leaving the bottom of ACCB
	// becomes the carry. ACC itself shifts as SFR does, sign-extending under
	// SXM.
	uint32_t acc = m_acc;
	uint32_t accb = m_accb;

	m_accb = (accb >> 1) | ((acc & 1) << 31);
	m_acc = m_st1.sxm ? uint32_t(int32_t(acc) >> 1) : (acc >> 1);
	m_st1.c = accb & 1;

	CYCLES(1);
}

void C5xCore::op_sub_mem()
{
	int32_t d;
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);
	int shift = (m_op >> 8) & 0xf;

	if (m_st1.sxm)
	{
		d = int32_t(uint32_t(int32_t(int16_t(data))) << shift);
	}
	else
	{
		d = (uint32_t)(uint16_t)(data) << shift;
	}

	m_acc = SUB(m_acc, d, false);

	CYCLES(1);
}

void C5xCore::op_sub_s16_mem()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	uint32_t value = uint32_t(data) << 16;
	// SPRU056D 6-260: with a 16-bit shift, a borrow clears C and no borrow
	// leaves it alone, so a 32-bit subtraction can chain its borrow.
	m_acc = SUB(uint32_t(m_acc), value, true);
	CYCLES(1);
}

void C5xCore::op_sub_simm()
{
	uint16_t imm = m_op & 0xff;

	m_acc = SUB(m_acc, imm, false);

	CYCLES(1);
}

void C5xCore::op_sub_limm()
{
	int32_t d;
	uint16_t imm = ROPCODE();
	int shift = m_op & 0xf;

	if (m_st1.sxm)
	{
		d = int32_t(uint32_t(int32_t(int16_t(imm))) << shift);
	}
	else
	{
		d = (uint32_t)(uint16_t)(imm) << shift;
	}

	m_acc = SUB(m_acc, d, false);

	CYCLES(2);
}

void C5xCore::op_subb()
{
	// SPRU056D 6-135: (ACC) - (dma) - (logical inversion of C) -> ACC, the
	// mirror of op_addc's carry-in. The borrow is the inverted carry, so a
	// set C subtracts nothing extra and a clear C subtracts one more.
	uint32_t value = DM_READ16(GET_ADDRESS());
	m_acc = SUB(uint32_t(m_acc), value + (m_st1.c ? 0u : 1u), false);
	CYCLES(1);
}

void C5xCore::op_subc()
{
	// SPRU056D 6-137: the conditional-subtract divide step, not a borrow
	// subtract - this body used to be op_subb's, which is a different
	// instruction. ACC - (dma << 15): a non-negative result is shifted up
	// with a one shifted in, a negative one leaves ACC shifted up alone,
	// which is what makes a repeated SUBC a restoring division.
	// It affects OV but OVM does not saturate it, and C is the borrow:
	// cleared if the subtraction borrows, set otherwise.
	uint32_t acc = uint32_t(m_acc);
	uint32_t divisor = uint32_t(DM_READ16(GET_ADDRESS())) << 15;
	uint32_t difference = acc - divisor;
	m_st1.c = acc >= divisor ? 1 : 0;
	if ((acc ^ divisor) & (acc ^ difference) & 0x80000000u) m_st0.ov = 1;
	if (int32_t(difference) >= 0)
		m_acc = int32_t((difference << 1) | 1u);
	else
		m_acc = int32_t(acc << 1);
	CYCLES(1);
}

void C5xCore::op_subs()
{
	m_acc = SUB(uint32_t(m_acc), DM_READ16(GET_ADDRESS()), false);
	CYCLES(1);
}

void C5xCore::op_subt()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	uint32_t value = m_st1.sxm ? uint32_t(int32_t(int16_t(data))) : uint32_t(data);
	m_acc = SUB(uint32_t(m_acc), value << (m_treg1 & 0xf), false);
	CYCLES(1);
}

void C5xCore::op_xor_mem()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_acc ^= (uint32_t)(data);

	CYCLES(1);
}

void C5xCore::op_xor_limm()
{
	uint32_t imm = ROPCODE();
	int shift = m_op & 0xf;

	m_acc ^= imm << shift;

	CYCLES(2);
}

void C5xCore::op_xor_s16_limm()
{
	uint16_t imm = ROPCODE();
	m_acc ^= uint32_t(imm) << 16;
	CYCLES(2);
}

void C5xCore::op_xorb()
{
	m_acc ^= m_accb;
	CYCLES(1);
}

void C5xCore::op_zalr()
{
	// SPRU056D 6-287: (dma) -> ACC(31-16), 8000h -> ACC(15-0). A memory load
	// with a rounding half-LSB, not a rounding of what the accumulator held.
	uint16_t data = DM_READ16(GET_ADDRESS());
	m_acc = int32_t((uint32_t(data) << 16) | 0x8000U);
	CYCLES(1);
}

void C5xCore::op_zap()
{
	m_acc = 0;
	m_preg = 0;

	CYCLES(1);
}

/*****************************************************************************/

void C5xCore::op_adrk()
{
	uint16_t imm = m_op & 0xff;
	UPDATE_AR(m_st0.arp, imm);

	CYCLES(1);
}

void C5xCore::op_cmpr()
{
	m_st1.tc = 0;

	switch (m_op & 0x3)
	{
		case 0:         // (CurrentAR) == ARCR
		{
			if (m_ar[m_st0.arp] == m_arcr)
			{
				m_st1.tc = 1;
			}
			break;
		}
		case 1:         // (CurrentAR) < ARCR
		{
			if (m_ar[m_st0.arp] < m_arcr)
			{
				m_st1.tc = 1;
			}
			break;
		}
		case 2:         // (CurrentAR) > ARCR
		{
			if (m_ar[m_st0.arp] > m_arcr)
			{
				m_st1.tc = 1;
			}
			break;
		}
		case 3:         // (CurrentAR) != ARCR
		{
			if (m_ar[m_st0.arp] != m_arcr)
			{
				m_st1.tc = 1;
			}
			break;
		}
	}

	CYCLES(1);
}

// Measured on the Courier C5x: all LAR AR0 encodings copy into ARCR/INDX
// when NDX is clear. See artifacts/ndx-addressing-02 and dsp-status-03.
void C5xCore::op_lar_mem()
{
	int arx = (m_op >> 8) & 0x7;
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_ar[arx] = data;
	if (arx == 0 && !m_pmst.ndx) m_arcr = m_indx = data;

	CYCLES(2);
}

void C5xCore::op_lar_simm()
{
	int arx = (m_op >> 8) & 0x7;
	m_ar[arx] = m_op & 0xff;
	if (arx == 0 && !m_pmst.ndx) m_arcr = m_indx = m_ar[0];

	CYCLES(2);
}

void C5xCore::op_lar_limm()
{
	int arx = m_op & 0x7;
	uint16_t imm = ROPCODE();
	m_ar[arx] = imm;
	if (arx == 0 && !m_pmst.ndx) m_arcr = m_indx = imm;

	CYCLES(2);
}

void C5xCore::op_ldp_mem()
{
	uint16_t ea = GET_ADDRESS();
	m_st0.dp = (DM_READ16(ea) & 0x01ff) << 7;
	note_dp(2);
	CYCLES(2);
}

void C5xCore::op_ldp_imm()
{
	m_st0.dp = (m_op & 0x1ff) << 7;
	note_dp(1);
	CYCLES(2);
}

void C5xCore::op_mar()
{
	// direct addressing is NOP
	if (m_op & 0x80)
	{
		GET_ADDRESS();
	}
	CYCLES(1);
}

void C5xCore::op_sar()
{
	int arx = (m_op >> 8) & 0x7;
	uint16_t ar = m_ar[arx];
	uint16_t ea = GET_ADDRESS();
	DM_WRITE16(ea, ar);

	CYCLES(1);
}

void C5xCore::op_sbrk()
{
	uint16_t imm = m_op & 0xff;
	UPDATE_AR(m_st0.arp, -imm);

	CYCLES(1);
}

/*****************************************************************************/

void C5xCore::op_b()
{
	uint16_t pma = ROPCODE();
	GET_ADDRESS();      // update AR/ARP

	CHANGE_PC(pma);
	CYCLES(4);
}

void C5xCore::op_bacc()
{
	CHANGE_PC((uint16_t)(m_acc));

	CYCLES(4);
}

void C5xCore::op_baccd()
{
	uint16_t pc = (uint16_t)(m_acc);

	delay_slot(m_pc);
	CHANGE_PC(pc);

	CYCLES(2);
}

void C5xCore::op_banz()
{
	uint16_t pma = ROPCODE();

	if (m_ar[m_st0.arp] != 0)
	{
		CHANGE_PC(pma);
		CYCLES(4);
	}
	else
	{
		CYCLES(2);
	}

	GET_ADDRESS();      // modify AR/ARP
}

void C5xCore::op_banzd()
{
	uint16_t pma = ROPCODE();
	const bool branch = m_ar[m_st0.arp] != 0;

	// The modify belongs to this instruction, so it has to be taken before
	// the delay slots run: delay_slot() overwrites m_op, and GET_ADDRESS()
	// reads its addressing mode out of m_op. Taken afterwards it applied the
	// last delay-slot instruction's field instead - for MICA's scheduler,
	// `banzd 4f6e, *` (no modify) followed by `lar ar7, *+` (post-increment)
	// left AR2 one word high, and the task restore read its resume PC out of
	// the forward link. op_bd and op_calld already order it this way.
	GET_ADDRESS();      // modify AR/ARP

	if (branch)
	{
		delay_slot(m_pc);
		CHANGE_PC(pma);
		CYCLES(2);
	}
	else
	{
		CYCLES(2);
	}
}

void C5xCore::op_bcnd()
{
	uint16_t pma = ROPCODE();

	if (GET_ZLVC_CONDITION((m_op >> 4) & 0xf, m_op & 0xf) && GET_TP_CONDITION((m_op >> 8) & 0x3))
	{
		CHANGE_PC(pma);
		CYCLES(4);

		// clear overflow
		if (m_op & 0x2)
			m_st0.ov = 0;
	}
	else
	{
		CYCLES(2);
	}
}

void C5xCore::op_bcndd()
{
	uint16_t pma = ROPCODE();

	if (GET_ZLVC_CONDITION((m_op >> 4) & 0xf, m_op & 0xf) && GET_TP_CONDITION((m_op >> 8) & 0x3))
	{
		// clear overflow
		if (m_op & 0x2)
			m_st0.ov = 0;

		delay_slot(m_pc);
		CHANGE_PC(pma);
		CYCLES(2);
	}
	else
	{
		CYCLES(2);
	}
}

void C5xCore::op_bd()
{
	uint16_t pma = ROPCODE();
	GET_ADDRESS();      // update AR/ARP

	delay_slot(m_pc);
	CHANGE_PC(pma);
	CYCLES(2);
}

void C5xCore::op_cala()
{
	note_stray_cala(uint16_t(m_acc));
	PUSH_STACK(m_pc);

	CHANGE_PC(m_acc);

	CYCLES(4);
}

// A delayed call pushes before its two delay words execute. If those words
// finish an active RPTB iteration, sequential fetch resumes at PASR, not at
// the linear address after the block. Keep the stack push timing, but predict
// the same redirection ROPCODE performs on the last delay-word fetch. The
// final iteration (BRCR == 0) still returns to the ordinary fall-through PC.
uint16_t C5xCore::delayed_call_return_pc() const
{
	if (m_pmst.braf && m_brcr > 0 && uint16_t(m_pc + 2) == m_paer)
		return m_pasr;
	return uint16_t(m_pc + 2);
}

void C5xCore::op_calad()
{
	uint16_t pma = m_acc;
	PUSH_STACK(delayed_call_return_pc());

	delay_slot(m_pc);
	CHANGE_PC(pma);

	CYCLES(2);
}

void C5xCore::op_call()
{
	uint16_t pma = ROPCODE();
	GET_ADDRESS();      // update AR/ARP
	PUSH_STACK(m_pc);

	CHANGE_PC(pma);

	CYCLES(4);
}

void C5xCore::op_calld()
{
	uint16_t pma = ROPCODE();
	GET_ADDRESS();      // update AR/ARP
	PUSH_STACK(delayed_call_return_pc());

	delay_slot(m_pc);
	CHANGE_PC(pma);

	CYCLES(2);
}

void C5xCore::op_cc()
{
	uint16_t pma = ROPCODE();

	if (GET_ZLVC_CONDITION((m_op >> 4) & 0xf, m_op & 0xf) && GET_TP_CONDITION((m_op >> 8) & 0x3))
	{
		PUSH_STACK(m_pc);

		CHANGE_PC(pma);
		CYCLES(4);

		// clear overflow
		if (m_op & 0x2)
			m_st0.ov = 0;
	}
	else
	{
		CYCLES(2);
	}
}

void C5xCore::op_ccd()
{
	uint16_t pma = ROPCODE();

	if (GET_ZLVC_CONDITION((m_op >> 4) & 0xf, m_op & 0xf) && GET_TP_CONDITION((m_op >> 8) & 0x3))
	{
		PUSH_STACK(delayed_call_return_pc());

		// clear overflow
		if (m_op & 0x2)
			m_st0.ov = 0;

		delay_slot(m_pc);
		CHANGE_PC(pma);
	}

	CYCLES(2);
}

void C5xCore::op_intr()
{
	// INTR K is the software form of an interrupt acknowledge. The low five
	// opcode bits select one of the 32 two-word vectors in the page selected
	// by PMST.IPTR; the fetch has already advanced PC to the return address.
	PUSH_STACK(m_pc);
	m_st0.intm = 1;
	save_interrupt_context();
	CHANGE_PC(uint16_t((m_pmst.iptr << 11) | ((m_op & 0x1f) << 1)));
	m_ff.idle = false;
	CYCLES(4);
}

void C5xCore::op_nmi()
{
	// The same as the pin, but not held off by a block repeat: it is one of the
	// block's own instructions. No context is saved (SPRU056D 6-179).
	PUSH_STACK(m_pc);
	m_st0.intm = 1;
	CHANGE_PC(uint16_t((m_pmst.iptr << 11) | 0x0024));
	m_ff.idle = false;
	CYCLES(4);
}

void C5xCore::op_retc()
{
	if (GET_ZLVC_CONDITION((m_op >> 4) & 0xf, m_op & 0xf) && GET_TP_CONDITION((m_op >> 8) & 0x3))
	{
		uint16_t pc = POP_STACK();
		CHANGE_PC(pc);
		CYCLES(4);
	}
	else
	{
		CYCLES(2);
	}
}

void C5xCore::op_retcd()
{
	if (GET_ZLVC_CONDITION((m_op >> 4) & 0xf, m_op & 0xf) && GET_TP_CONDITION((m_op >> 8) & 0x3))
	{
		uint16_t pc = POP_STACK();
		delay_slot(m_pc);
		CHANGE_PC(pc);
		CYCLES(2);
	}
	else
	{
		CYCLES(2);
	}
}

void C5xCore::op_rete()
{
	uint16_t pc = POP_STACK();
	CHANGE_PC(pc);

	restore_interrupt_context();

	m_st0.intm = 0;

	CYCLES(4);
}

void C5xCore::op_reti()
{
	uint16_t pc = POP_STACK();
	CHANGE_PC(pc);
	restore_interrupt_context();
	// Unlike RETE, RETI does not affect INTM (SPRU056D 6-207).
	// restore_interrupt_context preserves the ISR's current INTM value.
	CYCLES(4);
}

void C5xCore::op_trap()
{
	// Unlike INTR and NMI, it leaves INTM as it was (SPRU056D 6-277).
	PUSH_STACK(m_pc);
	CHANGE_PC(uint16_t((m_pmst.iptr << 11) | 0x0022));
	CYCLES(4);
}

void C5xCore::op_xc()
{
	// Evaluate the pipeline sample without replacing the architectural state
	// used by the following instruction. BIO is an external pin, not one of
	// the ALU/TC conditions captured here.
	const auto current = condition_state();
	m_acc = int32_t(uint32_t(m_xc_condition));
	m_st0.ov = (m_xc_condition >> 32) & 1;
	m_st1.c = (m_xc_condition >> 33) & 1;
	m_st1.tc = (m_xc_condition >> 34) & 1;
	const bool execute = GET_ZLVC_CONDITION((m_op >> 4) & 0xf, m_op & 0xf)
		&& GET_TP_CONDITION((m_op >> 8) & 0x3);
	m_acc = int32_t(uint32_t(current));
	m_st0.ov = (current >> 32) & 1;
	m_st1.c = (current >> 33) & 1;
	m_st1.tc = (current >> 34) & 1;
	if (execute)
	{
		CYCLES(1);
	}
	else
	{
		int n = ((m_op >> 12) & 0x1) + 1;
		// The skipped words are still fetched (and executed as NOPs), and a
		// block repeat is detected on that fetch: skipping the last word of an
		// RPTB body must still loop. CHANGE_PC(m_pc + n) bypassed the check.
		for (int k = 0; k < n; ++k)
		{
			const uint16_t before = m_pc;
			ROPCODE();
			if (m_pc != uint16_t(before + 1))
				break;
		}
		CYCLES(1 + n);
	}
}

/*****************************************************************************/

void C5xCore::op_bldd_slimm()
{
	uint16_t pfc = ROPCODE();

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = DM_READ16(pfc);
		DM_WRITE16(ea, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_bldd_dlimm()
{
	uint16_t pfc = ROPCODE();

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = DM_READ16(ea);
		DM_WRITE16(pfc, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_bldd_sbmar()
{
	uint16_t pfc = m_bmar;

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = DM_READ16(pfc);
		DM_WRITE16(ea, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_bldd_dbmar()
{
	uint16_t pfc = m_bmar;

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = DM_READ16(ea);
		DM_WRITE16(pfc, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_bldp()
{
	uint16_t pfc = m_bmar;

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = DM_READ16(ea);
		PM_WRITE16(pfc, data);
		pfc++;
		CYCLES(1);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_blpd_bmar()
{
	uint16_t pfc = m_bmar;

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = PM_READ16(pfc);
		DM_WRITE16(ea, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_blpd_imm()
{
	uint16_t pfc = ROPCODE();

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = PM_READ16(pfc);
		DM_WRITE16(ea, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

/*****************************************************************************/

void C5xCore::op_dmov()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t value = DM_READ16(ea);
	// SPRU056D 6-104: the delay-line copy exists only in on-chip RAM.
	// External memory and memory-mapped registers are read, without a write.
	const Region region = data_region(ea);
	if (region == Region::Daram || region == Region::Saram)
		DM_WRITE16(uint16_t(ea + 1), value);
	else {
		++m_delay_move_ignored;
		m_delay_move_last_pc = uint16_t(m_pc - 1);
		m_delay_move_last_address = ea;
	}
	CYCLES(1);
}

void C5xCore::op_in()
{
	// Under RPT the port address steps by one per repetition (SPRU056D
	// IN), so a repeated IN reads consecutive ports.
	uint16_t port = ROPCODE();
	do
	{
		uint16_t ea = GET_ADDRESS();
		DM_WRITE16(ea, IO_READ16(port));
		port++;
		CYCLES(3);
	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_lmmr()
{
	uint16_t pfc = ROPCODE();

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = DM_READ16(pfc);
		DM_WRITE16(ea & 0x7f, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_out()
{
	// As IN: a repeated OUT writes consecutive ports.
	uint16_t port = ROPCODE();
	do
	{
		uint16_t ea = GET_ADDRESS();
		IO_WRITE16(port, DM_READ16(ea));
		port++;
		CYCLES(3);
	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_smmr()
{
	uint16_t pfc = ROPCODE();

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = DM_READ16(ea & 0x7f);
		DM_WRITE16(pfc, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_tblr()
{
	uint16_t pfc = (uint16_t)(m_acc);

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = PM_READ16(pfc);
		DM_WRITE16(ea, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

void C5xCore::op_tblw()
{
	uint16_t pfc = (uint16_t)(m_acc);

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		uint16_t data = DM_READ16(ea);
		PM_WRITE16(pfc, data);
		pfc++;
		CYCLES(2);

	} while (m_rptc-- > 0);
	m_rptc = 0;
}

/*****************************************************************************/

void C5xCore::op_apl_dbmr()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	data &= m_dbmr;

	m_st1.tc = (data == 0) ? 1 : 0;

	DM_WRITE16(ea, data);
	CYCLES(1);
}

void C5xCore::op_apl_imm()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t imm = ROPCODE();
	uint16_t data = DM_READ16(ea);

	data &= imm;

	m_st1.tc = (data == 0) ? 1 : 0;

	DM_WRITE16(ea, data);
	CYCLES(2);
}

void C5xCore::op_cpl_dbmr()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);
	m_st1.tc = (data == m_dbmr) ? 1 : 0;
	CYCLES(1);
}

void C5xCore::op_cpl_imm()
{
	uint16_t imm = ROPCODE();
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_st1.tc = (data == imm) ? 1 : 0;

	CYCLES(2);
}

void C5xCore::op_opl_dbmr()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);
	data |= m_dbmr;

	m_st1.tc = (data == 0) ? 1 : 0;

	DM_WRITE16(ea, data);
	CYCLES(1);
}

void C5xCore::op_opl_imm()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t imm = ROPCODE();
	uint16_t data = DM_READ16(ea);
	data |= imm;

	m_st1.tc = (data == 0) ? 1 : 0;

	DM_WRITE16(ea, data);
	CYCLES(2);
}

void C5xCore::op_splk()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t imm = ROPCODE();

	DM_WRITE16(ea, imm);

	CYCLES(2);
}

void C5xCore::op_xpl_dbmr()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea) ^ m_dbmr;
	m_st1.tc = (data == 0) ? 1 : 0;
	DM_WRITE16(ea, data);
	CYCLES(1);
}

void C5xCore::op_xpl_imm()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t imm = ROPCODE();
	uint16_t data = DM_READ16(ea) ^ imm;
	m_st1.tc = (data == 0) ? 1 : 0;
	DM_WRITE16(ea, data);
	CYCLES(2);
}

void C5xCore::op_apac()
{
	int32_t spreg = PREG_PSCALER(m_preg);
	m_acc = ADD(m_acc, spreg, false);

	CYCLES(1);
}

void C5xCore::op_lph()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);
	m_preg = (m_preg & 0x0000ffff) | (uint32_t(data) << 16);
	CYCLES(1);
}

void C5xCore::op_lt()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_treg0 = data;
	if (m_pmst.trm == 0)
	{
		m_treg1 = data;
		m_treg2 = data;
	}

	CYCLES(1);
}

void C5xCore::op_lta()
{
	int32_t spreg;
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_treg0 = data;
	spreg = PREG_PSCALER(m_preg);
	m_acc = ADD(m_acc, spreg, false);
	if (m_pmst.trm == 0)
	{
		m_treg1 = data;
		m_treg2 = data;
	}

	CYCLES(1);
}

void C5xCore::op_ltd()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t value = DM_READ16(ea);
	m_treg0 = value;
	// LTD includes DMOV's on-chip-only delay-line copy (SPRU056D 6-142).
	const Region region = data_region(ea);
	if (region == Region::Daram || region == Region::Saram)
		DM_WRITE16(uint16_t(ea + 1), value);
	else {
		++m_delay_move_ignored;
		m_delay_move_last_pc = uint16_t(m_pc - 1);
		m_delay_move_last_address = ea;
	}
	m_acc = ADD(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
	if (!m_pmst.trm) { m_treg1 = value; m_treg2 = value; }
	CYCLES(1);
}

void C5xCore::op_ltp()
{
	uint16_t value = DM_READ16(GET_ADDRESS());
	m_treg0 = value;
	m_acc = PREG_PSCALER(m_preg);
	if (!m_pmst.trm) { m_treg1 = value; m_treg2 = value; }
	CYCLES(1);
}

void C5xCore::op_lts()
{
	uint16_t value = DM_READ16(GET_ADDRESS());
	m_treg0 = value;
	m_acc = SUB(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
	if (!m_pmst.trm) { m_treg1 = value; m_treg2 = value; }
	CYCLES(1);
}

// MAC, MACD, MADD and MADS all walk a coefficient table in PROGRAM memory
// while walking a data window, which is what makes them the C5x's FIR
// instructions (TMS320C5x User's Guide, SPRU056D, 6-141 to 6-152). Two
// details matter and were previously missing:
//
//   * Under RPT the program address advances with each repetition. These
//     therefore consume the repeat themselves, in the same shape as TBLR and
//     BLPD above; relying on the outer repeat loop re-executed the
//     instruction with the program address reset, so an N-tap filter
//     convolved its window against one constant coefficient.
//   * MADD and MADS take that program address from BMAR. Reading BMAR's
//     contents out of DATA memory returned zero for every coefficient table
//     this firmware uses, because they live in program memory beside the code
//     that scans them.
//
// All four load TREG0 with the data operand.

void C5xCore::op_mac()
{
	uint16_t pfc = ROPCODE();
	const uint16_t pma = pfc;
	uint16_t dma = 0;
	unsigned count = 0;

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		if (count == 0) dma = ea;
		uint16_t data = DM_READ16(ea);
		m_acc = ADD(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
		m_treg0 = data;
		// MAC is a 'C2x instruction, so with TRM clear it loads TREG1 and
		// TREG2 as well (SPRU056D PMST.TRM); MADS and MADD are 'C5x-only.
		if (!m_pmst.trm) m_treg1 = m_treg2 = data;
		m_preg = int32_t(int16_t(PM_READ16(pfc))) * int32_t(int16_t(data));
		pfc++;
		++count;

	} while (m_rptc-- > 0);
	m_rptc = 0;
	CYCLES(mac_cycles(pma, dma, count, false));
}

void C5xCore::op_macd()
{
	uint16_t pfc = ROPCODE();
	const uint16_t pma = pfc;
	uint16_t dma = 0;
	unsigned count = 0;

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		if (count == 0) dma = ea;
		uint16_t data = DM_READ16(ea);
		m_acc = ADD(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
		m_treg0 = data;
		if (!m_pmst.trm) m_treg1 = m_treg2 = data;   // 'C2x-compatible, as MAC
		m_preg = int32_t(int16_t(PM_READ16(pfc))) * int32_t(int16_t(data));
		// The delay-line move is available only in on-chip data RAM.
		// External data and registers behave as MAC (SPRU056D 6-154).
		const Region region = data_region(ea);
		if (region == Region::Daram || region == Region::Saram)
			DM_WRITE16(uint16_t(ea + 1), data);
		pfc++;
		++count;

	} while (m_rptc-- > 0);
	m_rptc = 0;
	CYCLES(mac_cycles(pma, dma, count, true));
}

void C5xCore::op_madd()
{
	uint16_t pfc = m_bmar;
	const uint16_t pma = pfc;
	uint16_t dma = 0;
	unsigned count = 0;

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		if (count == 0) dma = ea;
		uint16_t data = DM_READ16(ea);
		m_acc = ADD(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
		m_treg0 = data;
		m_preg = int32_t(int16_t(data)) * int32_t(int16_t(PM_READ16(pfc)));
		const Region region = data_region(ea);
		if (region == Region::Daram || region == Region::Saram)
			DM_WRITE16(uint16_t(ea + 1), data);
		pfc++;
		++count;

	} while (m_rptc-- > 0);
	m_rptc = 0;
	CYCLES(bmar_mac_cycles(pma, dma, count, true));
}

void C5xCore::op_mads()
{
	uint16_t pfc = m_bmar;
	const uint16_t pma = pfc;
	uint16_t dma = 0;
	unsigned count = 0;

	// RPTC reads 0 when no RPT is in force, so an unrepeated
	// instruction runs once and a repeated one RPTC+1 times, both
	// leaving RPTC at 0. See the note on m_rptc in c5x_core.h.
	do
	{
		uint16_t ea = GET_ADDRESS();
		if (count == 0) dma = ea;
		uint16_t data = DM_READ16(ea);
		m_acc = ADD(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
		m_treg0 = data;
		m_preg = int32_t(int16_t(data)) * int32_t(int16_t(PM_READ16(pfc)));
		pfc++;
		++count;

	} while (m_rptc-- > 0);
	m_rptc = 0;
	CYCLES(bmar_mac_cycles(pma, dma, count, false));
}

void C5xCore::op_mpy_mem()
{
	uint16_t ea = GET_ADDRESS();
	int16_t data = DM_READ16(ea);

	m_preg = (int32_t)(data) * (int32_t)(int16_t)(m_treg0);

	CYCLES(1);
}

void C5xCore::op_mpy_simm()
{
	int16_t immediate = (m_op & 0x1000) ? int16_t(m_op | 0xe000) : int16_t(m_op & 0x1fff);
	m_preg = int32_t(int16_t(m_treg0)) * int32_t(immediate);
	CYCLES(1);
}

void C5xCore::op_mpy_limm()
{
	m_preg = int32_t(int16_t(m_treg0)) * int32_t(int16_t(ROPCODE()));
	CYCLES(2);
}

void C5xCore::op_mpya()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	m_acc = ADD(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
	m_preg = int32_t(int16_t(m_treg0)) * int32_t(int16_t(data));
	CYCLES(1);
}

void C5xCore::op_mpys()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	m_acc = SUB(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
	m_preg = int32_t(int16_t(m_treg0)) * int32_t(int16_t(data));
	CYCLES(1);
}

void C5xCore::op_mpyu()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	m_preg = int32_t(uint32_t(m_treg0) * uint32_t(data));
	CYCLES(1);
}

void C5xCore::op_pac()
{
	m_acc = PREG_PSCALER(m_preg);
	CYCLES(1);
}

void C5xCore::op_spac()
{
	m_acc = SUB(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
	CYCLES(1);
}

void C5xCore::op_sph()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t spreg = (uint16_t)(PREG_PSCALER(m_preg) >> 16);
	DM_WRITE16(ea, spreg);

	CYCLES(1);
}

void C5xCore::op_spl()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t spreg = (uint16_t)(PREG_PSCALER(m_preg));
	DM_WRITE16(ea, spreg);

	CYCLES(1);
}

void C5xCore::op_spm()
{
	m_st1.pm = m_op & 0x3;

	CYCLES(1);
}

void C5xCore::op_sqra()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	m_acc = ADD(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
	m_treg0 = data;
	if (m_pmst.trm == 0) m_treg1 = m_treg2 = data;
	m_preg = int32_t(int16_t(m_treg0)) * int32_t(int16_t(m_treg0));
	CYCLES(1);
}

void C5xCore::op_sqrs()
{
	uint16_t data = DM_READ16(GET_ADDRESS());
	m_acc = SUB(uint32_t(m_acc), uint32_t(PREG_PSCALER(m_preg)), false);
	m_treg0 = data;
	if (m_pmst.trm == 0) m_treg1 = m_treg2 = data;
	m_preg = int32_t(int16_t(m_treg0)) * int32_t(int16_t(m_treg0));
	CYCLES(1);
}

void C5xCore::op_zpr()
{
	m_preg = 0;
	CYCLES(1);
}

void C5xCore::op_bit()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_st1.tc = (data >> (~m_op >> 8 & 0xf)) & 1;

	CYCLES(1);
}

void C5xCore::op_bitt()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);

	m_st1.tc = (data >> (~m_treg2 & 0xf)) & 1;

	CYCLES(1);
}

void C5xCore::op_clrc_ov()
{
	m_st0.ovm = 0;

	CYCLES(1);
}

void C5xCore::op_clrc_ext()
{
	m_st1.sxm = 0;

	CYCLES(1);
}

void C5xCore::op_clrc_hold()
{
	m_st1.hm = 0;
	CYCLES(1);
}

void C5xCore::op_clrc_tc()
{
	m_st1.tc = 0;
	CYCLES(1);
}

void C5xCore::op_clrc_carry()
{
	m_st1.c = 0;
	CYCLES(1);
}

void C5xCore::op_clrc_cnf()
{
	if (m_st1.cnf) invalidate_maps();
	m_st1.cnf = 0;

	CYCLES(1);
}

void C5xCore::op_clrc_intm()
{
	// step() checks again at the next boundary; doing it here as well lets a
	// flag that is already pending vector without one instruction of slack.
	m_st0.intm = 0;

	check_interrupts();

	CYCLES(1);
}

void C5xCore::op_clrc_xf()
{
	if (m_st1.xf) ++m_xf_falling_edges;
	m_st1.xf = 0;

	CYCLES(1);
}

void C5xCore::op_idle()
{
	m_ff.idle = true;
}

void C5xCore::op_idle2()
{
	// IDLE2 stops instruction fetch until a peripheral edge or NMI wakes the
	// clock domain. INTM still controls vectoring after wake; the Quad's
	// 0x8329 loop intentionally wakes and polls its mailbox itself.
	m_ff.idle2 = true;
}

void C5xCore::op_lst_st0()
{
	uint16_t value = DM_READ16(GET_ADDRESS());
	m_st0.arp = (value >> 13) & 7;
	m_st0.ov = (value >> 12) & 1;
	m_st0.ovm = (value >> 11) & 1;
	// INTM is deliberately unaffected by LST #0.
	// m_st0.dp is held pre-shifted, as LDP stores it and GET_ADDRESS uses it.
	m_st0.dp = (value & 0x1ff) << 7;
	note_dp(3);
	CYCLES(2);
}

void C5xCore::op_lst_st1()
{
	uint16_t value = DM_READ16(GET_ADDRESS());
	m_st1.arb = (value >> 13) & 7;
	m_st0.arp = m_st1.arb;
	if (m_st1.cnf != ((value >> 12) & 1)) invalidate_maps();
	m_st1.cnf = (value >> 12) & 1;
	m_st1.tc = (value >> 11) & 1;
	m_st1.sxm = (value >> 10) & 1;
	m_st1.c = (value >> 9) & 1;
	m_st1.hm = (value >> 6) & 1;
	m_st1.xf = (value >> 4) & 1;
	m_st1.pm = value & 3;
	CYCLES(2);
}

void C5xCore::op_pop()
{
	m_acc = POP_STACK();

	CYCLES(1);
}

void C5xCore::op_popd()
{
	DM_WRITE16(GET_ADDRESS(), POP_STACK());
	CYCLES(1);
}

void C5xCore::op_pshd()
{
	PUSH_STACK(DM_READ16(GET_ADDRESS()));
	CYCLES(1);
}

void C5xCore::op_push()
{
	PUSH_STACK(uint16_t(m_acc));
	CYCLES(1);
}

void C5xCore::op_rpt_mem()
{
	uint16_t ea = GET_ADDRESS();
	uint16_t data = DM_READ16(ea);
	m_rptc = data;
	m_rpt_start = m_pc;
	m_rpt_end = m_pc;
	m_repeat_active = true;

	CYCLES(1);
}

void C5xCore::op_rpt_limm()
{
	m_rptc = (uint16_t)ROPCODE();
	m_rpt_start = m_pc;
	m_rpt_end = m_pc;
	m_repeat_active = true;

	CYCLES(2);
}

void C5xCore::op_rpt_simm()
{
	m_rptc = (m_op & 0xff);
	m_rpt_start = m_pc;
	m_rpt_end = m_pc;
	m_repeat_active = true;

	CYCLES(1);
}

void C5xCore::op_rptb()
{
	uint16_t pma = ROPCODE();
	m_pmst.braf = 1;
	m_pasr = m_pc;
	m_paer = pma + 1;

	CYCLES(2);
}

void C5xCore::op_rptz()
{
	m_acc = 0;
	m_preg = 0;
	m_rptc = uint16_t(ROPCODE());
	m_rpt_start = m_pc;
	m_rpt_end = m_pc;
	m_repeat_active = true;
	CYCLES(2);
}

void C5xCore::op_setc_ov()
{
	m_st0.ovm = 1;

	CYCLES(1);
}

void C5xCore::op_setc_ext()
{
	m_st1.sxm = 1;

	CYCLES(1);
}

void C5xCore::op_setc_hold()
{
	m_st1.hm = 1;
	CYCLES(1);
}

void C5xCore::op_setc_tc()
{
	m_st1.tc = 1;

	CYCLES(1);
}

void C5xCore::op_setc_carry()
{
	m_st1.c = 1;
	CYCLES(1);
}

void C5xCore::op_setc_xf()
{
	m_st1.xf = 1;

	CYCLES(1);
}

void C5xCore::op_setc_cnf()
{
	if (!m_st1.cnf) invalidate_maps();
	m_st1.cnf = 1;

	CYCLES(1);
}

void C5xCore::op_setc_intm()
{
	m_st0.intm = 1;

	CYCLES(1);
}

void C5xCore::op_sst_st0()
{
	uint16_t saved_dp = m_st0.dp;
	if (!(m_op & 0x80)) m_st0.dp = 0;
	uint16_t ea = GET_ADDRESS();
	m_st0.dp = saved_dp;
	uint16_t value = uint16_t((m_st0.arp << 13) | (m_st0.ov << 12) |
		(m_st0.ovm << 11) | 0x0400 | (m_st0.intm << 9) | (m_st0.dp >> 7));
	DM_WRITE16(ea, value);
	CYCLES(1);
}

void C5xCore::op_sst_st1()
{
	uint16_t saved_dp = m_st0.dp;
	if (!(m_op & 0x80)) m_st0.dp = 0;
	uint16_t ea = GET_ADDRESS();
	m_st0.dp = saved_dp;
	uint16_t value = uint16_t((m_st1.arb << 13) | (m_st1.cnf << 12) |
		(m_st1.tc << 11) | (m_st1.sxm << 10) | (m_st1.c << 9) | 0x0180 |
		(m_st1.hm << 6) | 0x0020 | (m_st1.xf << 4) | 0x000c | m_st1.pm);
	DM_WRITE16(ea, value);
	CYCLES(1);
}

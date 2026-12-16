// Generated adaptation of MAME 0.289 midwayic.cpp, BSD-3-Clause, Aaron Giles.
#include "ioasic.hpp"
#define LOGPIC(...) do{}while(0)
#define LOGNVRAM(...) do{}while(0)
using u8=uint8_t;
struct system_time {struct {unsigned second=0,minute=0,hour=0,weekday=1,mday=7,month=11,year=2026;} local_time;};
void SerialPic2::generate_serial_data(int upper)
{
	int year = 1999, month = 12, day = 11;
	uint32_t serial_number, temp;
	uint8_t serial_digit[9];

	serial_number = 123450;
	serial_number += upper * 1000000;
	serial_number += this->serial_digit & 0x0f;

	serial_digit[0] = (serial_number / 100000000) % 10;
	serial_digit[1] = (serial_number / 10000000) % 10;
	serial_digit[2] = (serial_number / 1000000) % 10;
	serial_digit[3] = (serial_number / 100000) % 10;
	serial_digit[4] = (serial_number / 10000) % 10;
	serial_digit[5] = (serial_number / 1000) % 10;
	serial_digit[6] = (serial_number / 100) % 10;
	serial_digit[7] = (serial_number / 10) % 10;
	serial_digit[8] = (serial_number / 1) % 10;

	m_data[12] = random_byte() & 0xff;
	m_data[13] = random_byte() & 0xff;

	m_data[14] = 0; // ???
	m_data[15] = 0; // ???

	temp = 0x174 * (year - 1980) + 0x1f * (month - 1) + day;
	m_data[10] = (temp >> 8) & 0xff;
	m_data[11] = temp & 0xff;

	temp = serial_digit[4] + serial_digit[7] * 10 + serial_digit[1] * 100;
	temp = (temp + 5 * m_data[13]) * 0x1bcd + 0x1f3f0;
	m_data[7] = temp & 0xff;
	m_data[8] = (temp >> 8) & 0xff;
	m_data[9] = (temp >> 16) & 0xff;

	temp = serial_digit[6] + serial_digit[8] * 10 + serial_digit[0] * 100 + serial_digit[2] * 10000;
	temp = (temp + 2 * m_data[13] + m_data[12]) * 0x107f + 0x71e259;
	m_data[3] = temp & 0xff;
	m_data[4] = (temp >> 8) & 0xff;
	m_data[5] = (temp >> 16) & 0xff;
	m_data[6] = (temp >> 24) & 0xff;

	temp = serial_digit[5] * 10 + serial_digit[3] * 100;
	temp = (temp + m_data[12]) * 0x245 + 0x3d74;
	m_data[0] = temp & 0xff;
	m_data[1] = (temp >> 8) & 0xff;
	m_data[2] = (temp >> 16) & 0xff;
}

u8 SerialPic2::status_r()
{
	uint8_t result = 0;

	if (!false)
	{
		// if we're still holding the data ready bit high, do it
		if (m_latch & 0xf00)
		{
			if (now > m_latch_expire_time)
				m_latch &= 0xff;
			else
				m_latch -= 0x100;
			result = 1;
		}

		LOGPIC("%s:PIC status %d\n", machine().describe_context(), result);
	}
	return result;
}

u8 SerialPic2::read()
{
	uint8_t result = 0;

	// PIC data register
	if (!false)
		LOGPIC("%s:PIC data read (index=%d total=%d latch=%03X) =", machine().describe_context(), m_index, m_total, m_latch);

	// return the current result
	if (m_latch & 0xf00)
		result = m_latch & 0xff;

	// otherwise, return 0xff if we have data ready
	else if (m_index < m_total)
		result = 0xff;

	if (!false)
		LOGPIC("%02X\n", result);
	return result;
}

void SerialPic2::write(u8 data)
{
	// PIC command register
	if (m_state == 0)
		LOGPIC("%s:PIC command %02X\n", machine().describe_context(), data);
	else
		LOGPIC("%s:PIC data %02X\n", machine().describe_context(), data);

	// store in the latch, along with a bit to indicate we have data
	m_latch = (data & 0x00f) | 0x480;
	m_latch_expire_time = now + uint64_t(30000);
	if (data & 0x10)
	{
		int cmd = m_state ? (m_state & 0x0f) : (m_latch & 0x0f);
		switch (cmd)
		{
			// written to latch the next byte of data
			case 0:
				if (m_index < m_total)
					m_latch = 0x400 | m_buffer[m_index++];
				break;

			// fetch the serial number
			case 1:
				// note: Biofreaks assumes that it can latch the next byte this way
				if (m_index < m_total)
					m_latch = 0x400 | m_buffer[m_index++];
				else
				{
					memcpy(m_buffer, m_data, 16);
					m_total = 16;
					m_index = 0;
					++serial_debug_breaks; // Debugger notification only; no guest hardware effect.
				}
				break;

			// read the clock
			case 3:
			{
				// stuff it into the data bytes
				m_index = 0;
				m_total = 0;

				if (!m_time_just_written)
				{
					// if we haven't written a new time recently, use the real live time
					system_time systime;
					// Deterministic base-date fixture declared above.

					m_buffer[m_total++] = make_bcd(systime.local_time.second);
					m_buffer[m_total++] = make_bcd(systime.local_time.minute);
					m_buffer[m_total++] = make_bcd(systime.local_time.hour);
					m_buffer[m_total++] = make_bcd(systime.local_time.weekday + 1);
					m_buffer[m_total++] = make_bcd(systime.local_time.mday);
					m_buffer[m_total++] = make_bcd(systime.local_time.month + 1);
					m_buffer[m_total++] = make_bcd(systime.local_time.year - 1900 - m_yearoffs);
				}
				else
				{
					// otherwise, just parrot back what was written to pass self tests
					m_buffer[m_total++] = m_time_buf[0];
					m_buffer[m_total++] = m_time_buf[1];
					m_buffer[m_total++] = m_time_buf[2];
					m_buffer[m_total++] = m_time_buf[3];
					m_buffer[m_total++] = m_time_buf[4];
					m_buffer[m_total++] = m_time_buf[5];
					m_buffer[m_total++] = m_time_buf[6];
				}
				break;
			}

			// write the clock
			case 4:

				if (m_state == 0)
				{
					// if coming from state 0, go to state 1 (this is just the command byte)
					m_state = 0x14;
					m_time_index = 0;
				}
				else if (m_state == 0x14)
				{
					// if in states 1-2 put data in the buffer until it's full
					m_time_buf[m_time_index] = m_latch & 0x0f;
					m_state = 0x24;
				}
				else if (m_state == 0x24)
				{
					m_time_buf[m_time_index++] |= m_latch << 4;
					if (m_time_index < 7)
					{
						// if less than 7 bytes accumulated, go back to state 1
						m_state = 0x14;
					}
					else
					{
						// otherwise, flag the time as having just been written for 1/2 second
						time_write_expires = now + 15000000;
						m_time_just_written = 1;
						m_state = 0;
					}
				}
				break;

			// write to NVRAM
			case 5:
				if (m_state == 0)
				{
					// if coming from state 0, go to state 1 (this is just the command byte)
					m_state = 0x15;
				}
				else if (m_state == 0x15)
				{
					// coming from state 1, go to state 2 and latch the low 4 address bits
					m_nvram_addr = m_latch & 0x0f;
					m_state = 0x25;
				}
				else if (m_state == 0x25)
				{
					// coming from state 2, go to state 3 and latch the high 4 address bits
					m_state = 0x35;
					m_nvram_addr |= m_latch << 4;
				}
				else if (m_state == 0x35)
				{
					// coming from state 3, go to state 4 and write the low 4 bits
					m_state = 0x45;
					m_nvram[m_nvram_addr] = m_latch & 0x0f;
				}
				else if (m_state == 0x45)
				{
					// coming from state 4, reset the states and write the upper 4 bits
					m_state = 0;
					m_nvram[m_nvram_addr] |= m_latch << 4;
					LOGNVRAM("Write byte %02X = %02X\n", m_nvram_addr, m_nvram[m_nvram_addr]);
				}
				break;

			// read from NVRAM
			case 6:
				if (m_state == 0)
				{
					// if coming from state 0, go to state 1 (this is just the command byte)
					m_state = 0x16;
				}
				else if (m_state == 0x16)
				{
					// coming from state 1, go to state 2 and latch the low 4 address bits
					m_nvram_addr = m_latch & 0x0f;
					m_state = 0x26;
				}
				else if (m_state == 0x26)
				{
					// coming from state 2, reset the states and make the data available
					m_state = 0;
					m_nvram_addr |= m_latch << 4;

					m_total = 0;
					m_index = 0;
					m_buffer[m_total++] = m_nvram[m_nvram_addr];
					LOGNVRAM("Read byte %02X = %02X\n", m_nvram_addr, m_nvram[m_nvram_addr]);
				}
				break;

			// reflect inverted? (Cruisin' Exotica)
			case 8:
				m_latch = 0x400 | (~cmd & 0xff);
				break;
		}
	}
}


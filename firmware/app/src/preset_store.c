/* SPDX-License-Identifier: MIT */
#include "preset_store.h"
#include <string.h>
#include <zephyr/drivers/eeprom.h>
#include <zephyr/sys/crc.h>

/* Two independent 16-byte slots at EEPROM offset zero. Byte fields keep the
 * format independent of compiler enum size, struct padding and endianness.
 * V4 uses bit 7 of mode to select the alternate OLED address, freeing byte 9
 * for the board ID. The commit byte stays in its own STM32 EEPROM word.
 */
struct preset_record {
	uint8_t version;
	uint8_t sequence;
	uint8_t mode;
	uint8_t value[6];
	union {
		uint8_t board_id;
		uint8_t legacy_oled_address; /* v2 and v3, CRC in v1 */
	};
	uint8_t led_timeout_s; /* CRC in v2 */
	uint8_t crc;
	uint8_t committed;
	uint8_t padding[3];
};

enum { FORMAT_VERSION = 4, OLED_LOW_FLAG = 0x80, COMMITTED = 0xa5 };
#define EEPROM_NODE DT_NODELABEL(eeprom)
static const struct device *const storage = DEVICE_DT_GET(EEPROM_NODE);
BUILD_ASSERT(MODE_COUNT == 6 && sizeof(struct preset_record) == 16);
BUILD_ASSERT(offsetof(struct preset_record, committed) == 12);
BUILD_ASSERT(DT_REG_SIZE(EEPROM_NODE) >= 2 * sizeof(struct preset_record));

static bool decode(struct preset_record *record)
{
	if (record->committed != COMMITTED || !record->version || record->version > FORMAT_VERSION) {
		return false;
	}
	size_t crc_offset = offsetof(struct preset_record, crc);
	if (record->version == 1) {
		crc_offset = offsetof(struct preset_record, legacy_oled_address);
	} else if (record->version == 2) {
		crc_offset = offsetof(struct preset_record, led_timeout_s);
	}
	const uint8_t *bytes = (const uint8_t *)record;
	if (crc8_ccitt(0, bytes, crc_offset) != bytes[crc_offset]) {
		return false;
	}
	uint8_t mode = record->version < 4 ? record->mode : record->mode & ~OLED_LOW_FLAG;
	if (mode >= MODE_COUNT) {
		return false;
	}
	for (size_t i = 0; i < MODE_COUNT; ++i) {
		unsigned int count = record->version == 1 ? VALUE_COUNT : lesson_value_count(i);
		if (record->value[i] >= count) {
			return false;
		}
	}
	/* Normalize older settings in RAM only, retaining the version until a save. */
	if (record->version < 4) {
		uint8_t address = record->version == 1 ? OLED_ADDRESS_DEFAULT :
				  record->legacy_oled_address;
		if (!oled_address_valid(address)) {
			return false;
		}
		if (address == OLED_ADDRESS_LOW) {
			record->mode |= OLED_LOW_FLAG;
		}
		record->board_id = 0;
	}
	if (record->version < 3) {
		record->led_timeout_s = LED_TIMEOUT_DEFAULT_S;
	}
	return true;
}

static int latest(struct preset_record *result)
{
	struct preset_record slots[2];
	if (!device_is_ready(storage)) {
		return -ENODEV;
	}
	int rc = eeprom_read(storage, 0, slots, sizeof(slots));
	if (rc) {
		return rc;
	}
	int slot = 0;
	if (!decode(&slots[0])) {
		if (!decode(&slots[1])) {
			return -ENOENT;
		}
		slot = 1;
	} else if (decode(&slots[1]) && slots[1].sequence == (uint8_t)(slots[0].sequence + 1)) {
		slot = 1;
	}
	*result = slots[slot];
	return slot;
}

int preset_load(struct lesson *lesson, struct panel_settings *panel)
{
	struct preset_record record;
	int slot = latest(&record);
	if (slot < 0) {
		return slot;
	}
	*lesson = (struct lesson)LESSON_DEFAULT;
	lesson->mode = record.mode & ~OLED_LOW_FLAG;
	panel->oled_address = record.mode & OLED_LOW_FLAG ? OLED_ADDRESS_LOW : OLED_ADDRESS_DEFAULT;
	panel->led_timeout_s = record.led_timeout_s;
	panel->board_id = record.board_id;
	memcpy(lesson->value, record.value, sizeof(record.value));
	return 0;
}

int preset_save(const struct lesson *lesson, const struct panel_settings *panel)
{
	if (!oled_address_valid(panel->oled_address)) {
		return -EINVAL;
	}
	struct preset_record record = {0};
	int slot = latest(&record);
	if (slot < 0 && slot != -ENOENT) {
		return slot;
	}
	uint8_t mode = lesson->mode | (panel->oled_address == OLED_ADDRESS_LOW ? OLED_LOW_FLAG : 0);
	if (slot >= 0 && record.version == FORMAT_VERSION && record.mode == mode &&
	    record.board_id == panel->board_id &&
	    record.led_timeout_s == panel->led_timeout_s &&
	    memcmp(record.value, lesson->value, sizeof(record.value)) == 0) {
		return 0;
	}
	int target_slot = (slot == 0) ? 1 : 0;
	int offset = target_slot * sizeof(record);
	record.sequence++;
	record.version = FORMAT_VERSION;
	record.board_id = panel->board_id;
	record.led_timeout_s = panel->led_timeout_s;
	record.mode = mode;
	memcpy(record.value, lesson->value, sizeof(record.value));
	record.crc = crc8_ccitt(0, (const uint8_t *)&record, offsetof(struct preset_record, crc));

	const int marker = offset + offsetof(struct preset_record, committed);
	uint8_t flag = 0;
	int rc = eeprom_write(storage, marker, &flag, 1);
	if (!rc) {
		rc = eeprom_write(storage, offset, &record, offsetof(struct preset_record, committed));
	}
	if (!rc) {
		flag = COMMITTED;
		rc = eeprom_write(storage, marker, &flag, 1);
	}
	if (rc) {
		return rc;
	}

	/* Confirm that a boot would select the new record, including its sequence
	 * and checksum. The commit marker is checked by decode().
	 */
	struct preset_record saved;
	int selected = latest(&saved);
	if (selected < 0) {
		return selected;
	}
	if (selected != target_slot ||
	    memcmp(&saved, &record, offsetof(struct preset_record, committed)) != 0) {
		return -EIO;
	}
	return 0;
}

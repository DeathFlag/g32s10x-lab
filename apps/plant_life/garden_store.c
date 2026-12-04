#include "garden_store.h"
#include "garden_board.h"

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SEED_MAGIC 0x44454553U

static const char *last_error = "ok";

const char *garden_store_last_error(void) { return last_error; }

const char *garden_store_path(uint8_t slot)
{
    return slot & 1U ? GARDEN_SD_ROOT "/world_b.sav" : GARDEN_SD_ROOT "/world_a.sav";
}

static uint32_t crc32_bytes(const void *data, size_t len)
{
    const uint8_t *bytes = data;
    uint32_t crc = ~0U;
    for (size_t i = 0; i < len; i++) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; bit++)
            crc = (crc >> 1U) ^ ((crc & 1U) ? 0xedb88320U : 0U);
    }
    return ~crc;
}

/* The original firmware updated the whole CRC in the inner loop, then
 * XORed the old high bits again. Only version-1 verification uses that recurrence. */
static uint32_t legacy_checksum(const void *data,size_t length)
{
    const uint8_t *bytes=data;
    uint32_t crc=~0U;
    for(size_t i=0;i<length;i++){
        uint32_t byte=crc^bytes[i];
        for(unsigned bit=0;bit<8;bit++)
            byte=(byte>>1)^((byte&1U)?0xedb88320U:0U);
        crc=(crc>>8)^byte;
    }
    return ~crc;
}

static int path_in(char *out, size_t length, const char *dir, const char *name)
{
    int n = snprintf(out, length, "%s/%s", dir, name);
    return n > 0 && (size_t)n < length;
}

static int dir_ready(const char *dir)
{
    struct stat info;
    if (mkdir(dir, 0755) == 0) return 1;
    return stat(dir, &info) == 0 && S_ISDIR(info.st_mode);
}

static unsigned newer(uint32_t a, uint32_t b)
{
    uint32_t distance = a - b;
    return distance && distance < UINT32_MAX / 2U + 1U;
}

static int finish_file(FILE *file, int written)
{
    int success = written && fflush(file) == 0 && fsync(fileno(file)) == 0;
    return fclose(file) == 0 && success;
}

/* Return 1 for a missing slot, -1 for a corrupt or unsupported slot. */
static int read_slot(const char *path, garden_store_header_t *header, world_t *world)
{
    memset(world, 0, sizeof(*world));
    FILE *file = fopen(path, "rb");
    if (!file) return errno == ENOENT ? 1 : -1;
    const int got_header = fread(header, sizeof(*header), 1, file) == 1;
    int ok = got_header && header->magic == GARDEN_STORE_MAGIC && header->serial != 0;
    if (ok && header->version == 1U) {
        ok = header->payload_bytes == WORLD_LEGACY_BYTES;
    } else if (ok && header->version == WORLD_VERSION) {
        ok = header->payload_bytes == sizeof(*world) &&
            header->reserved == crc32_bytes(header, offsetof(garden_store_header_t, reserved));
    } else {
        ok = 0;
    }
    if (ok) {
        ok = fread(world, 1, header->payload_bytes, file) == header->payload_bytes &&
            fgetc(file) == EOF && !ferror(file) && world->version == header->version;
    }
    if(ok){
        uint32_t checksum=header->version==1?legacy_checksum(world,header->payload_bytes):
            crc32_bytes(world,header->payload_bytes);
        ok=checksum==header->checksum && world_validate(world);
    }
    fclose(file);
    if (!ok) return -1;
    if (header->version == 1U) world_upgrade_v1(world);
    return 0;
}

static int choose_world(const char *dir, garden_store_info_t *info, world_t *dst)
{
    static const char *const names[2] = {"world_a.sav", "world_b.sav"};
    world_t world;
    char path[120];
    int invalid = 0;
    memset(info, 0, sizeof(*info));
    for (uint8_t i = 0; i < 2; i++) {
        if (!path_in(path, sizeof(path), dir, names[i])) return -1;
        garden_store_header_t header;
        int rc = read_slot(path, &header, &world);
        if (rc < 0) invalid++;
        if (rc || (info->valid && !newer(header.serial, info->serial))) continue;
        *info = (garden_store_info_t){
            .valid = 1, .serial = header.serial, .slot = i,
            .day = world.day, .hour = world.hour, .coins = world.coins
        };
        if (dst) *dst = world;
    }
    if (info->valid) return 0;
    return invalid ? -1 : 1;
}

uint32_t garden_store_scan(garden_store_info_t *info)
{
    garden_store_info_t current;
    int rc = choose_world(GARDEN_SD_ROOT, &current, NULL);
    if (info) *info = current;
    last_error = rc < 0 ? "invalid slot" : "ok";
    return current.serial;
}

int garden_store_save_in(const char *dir, const world_t *world)
{
    if (!dir_ready(dir) || world->version != WORLD_VERSION || !world_validate(world)) {
        last_error = "invalid world or directory";
        return -1;
    }
    garden_store_info_t current;
    choose_world(dir, &current, NULL);
    uint32_t serial = current.serial + 1U;
    if (!serial) serial = 1;
    char path[120];
    const char *slot = current.valid && current.slot == 0 ? "world_b.sav" : "world_a.sav";
    if (!path_in(path, sizeof(path), dir, slot)) {
        last_error = "path too long";
        return -1;
    }
    garden_store_header_t header = {
        .magic = GARDEN_STORE_MAGIC, .version = WORLD_VERSION, .serial = serial,
        .payload_bytes = sizeof(*world), .checksum = crc32_bytes(world, sizeof(*world))
    };
    header.reserved = crc32_bytes(&header, offsetof(garden_store_header_t, reserved));
    FILE *file = fopen(path, "wb");
    if (!file) {
        last_error = "open save for write";
        return -2;
    }
    if (!finish_file(file, fwrite(&header, sizeof(header), 1, file) == 1 &&
                           fwrite(world, sizeof(*world), 1, file) == 1)) {
        last_error = "write or sync failed";
        return -3;
    }
    world_t copy;
    garden_store_header_t stored;
    if (read_slot(path, &stored, &copy) || stored.serial != serial ||
        memcmp(world, &copy, sizeof(copy))) {
        last_error = "readback mismatch";
        return -4;
    }
    last_error = "ok";
    return 0;
}

int garden_store_load_in(const char *dir, world_t *world)
{
    garden_store_info_t info;
    int rc = choose_world(dir, &info, world);
    last_error = rc < 0 ? "no valid save slot" : "ok";
    return rc;
}

int garden_store_save(const world_t *world, uint32_t seed, uint32_t serial)
{
    (void)seed;
    (void)serial;
    return garden_store_save_in(GARDEN_SD_ROOT, world);
}

int garden_store_load(world_t *world)
{
    return garden_store_load_in(GARDEN_SD_ROOT, world);
}

int garden_store_reset(void)
{
    int ok = 1;
    for (unsigned i = 0; i < 2; i++)
        if (remove(garden_store_path((uint8_t)i)) != 0 && errno != ENOENT) ok = 0;
    last_error = ok ? "ok" : "remove save failed";
    return ok ? 0 : -1;
}

typedef struct {
    uint32_t magic, serial, crc;
    garden_seed_t value;
} seed_record_t;

static int seed_valid(const garden_seed_t *seed)
{
    if (seed->grid != 128 && seed->grid != 256 && seed->grid != 512) return 0;
    if (seed->mode > LIFE_MODE_LENIA || seed->preset >= life_preset_count(seed->mode)) return 0;
    return seed->steps >= 1 && seed->steps <= 4;
}

static uint32_t seed_crc(const seed_record_t *record)
{
    const uint32_t payload_crc = crc32_bytes(&record->value, sizeof(record->value));
    return payload_crc ^ crc32_bytes(&record->serial, sizeof(record->serial));
}

static int read_seed(const char *path, seed_record_t *record)
{
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    int ok = fread(record, sizeof(*record), 1, file) == 1 && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return ok && record->magic == SEED_MAGIC && record->serial && record->crc == seed_crc(record) &&
        seed_valid(&record->value);
}

int garden_store_seed(const char *dir, garden_seed_t *seed, int save)
{
    char a[120], b[120];
    if (!path_in(a, sizeof(a), dir, "ecosystem_a.seed") ||
        !path_in(b, sizeof(b), dir, "ecosystem_b.seed")) return -1;
    seed_record_t first, second;
    int va = read_seed(a, &first), vb = read_seed(b, &second);
    int use_b = vb && (!va || newer(second.serial, first.serial));
    if (!save) {
        if (!va && !vb) return 1;
        *seed = use_b ? second.value : first.value;
        return 0;
    }
    if (!dir_ready(dir) || !seed_valid(seed)) return -1;
    uint32_t next = use_b ? second.serial + 1U : va ? first.serial + 1U : 1U;
    seed_record_t record = {.magic = SEED_MAGIC, .serial = next ? next : 1U, .value = *seed};
    record.crc = seed_crc(&record);
    const char *path = va && !use_b ? b : a;
    FILE *file = fopen(path, "wb");
    if (!file || !finish_file(file, fwrite(&record, sizeof(record), 1, file) == 1)) return -2;
    seed_record_t verify;
    return read_seed(path, &verify) && verify.serial == record.serial && verify.crc == record.crc ? 0 : -3;
}

static void little(uint8_t *target, uint32_t value, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; i++) target[i] = (uint8_t)(value >> (8U * i));
}

int garden_store_bmp(const char *dir, const uint16_t *pixels, unsigned width,
                     unsigned height, uint32_t tag, char *output, size_t length)
{
    if (!pixels || !width || width > GARDEN_WIDTH || !height || height > GARDEN_HEIGHT ||
        !dir_ready(dir)) return -1;
    char name[48], path[120];
    for (unsigned suffix = 0; ; suffix++) {
        if (suffix >= 128) return -1;
        snprintf(name, sizeof(name), "frame-%lu-%u.bmp", (unsigned long)tag, suffix);
        if (!path_in(path, sizeof(path), dir, name)) return -1;
        struct stat exists;
        if (stat(path, &exists) != 0) break;
    }
    FILE *file = fopen(path, "wb");
    if (!file) return -1;
    unsigned stride = (width * 3U + 3U) & ~3U;
    uint8_t header[54] = {'B', 'M'};
    little(header + 2, sizeof(header) + stride * height, 4);
    little(header + 10, sizeof(header), 4);
    little(header + 14, 40, 4);
    little(header + 18, width, 4);
    little(header + 22, height, 4);
    little(header + 26, 1, 2);
    little(header + 28, 24, 2);
    little(header + 34, stride * height, 4);
    int ok = fwrite(header, sizeof(header), 1, file) == 1;
    uint8_t row[GARDEN_WIDTH * 3U + 3U] = {0};
    for (unsigned y = height; y && ok; y--) {
        const uint16_t *source = pixels + (y - 1U) * width;
        for (unsigned x = 0; x < width; x++) {
            uint16_t p = source[x];
            unsigned r = p >> 11, g = (p >> 5) & 63U, b = p & 31U;
            row[3U * x] = (uint8_t)((b << 3) | (b >> 2));
            row[3U * x + 1] = (uint8_t)((g << 2) | (g >> 4));
            row[3U * x + 2] = (uint8_t)((r << 3) | (r >> 2));
        }
        ok = fwrite(row, stride, 1, file) == 1;
    }
    if (!finish_file(file, ok)) {
        remove(path);
        return -2;
    }
    if (output && length) snprintf(output, length, "%s", name);
    return 0;
}

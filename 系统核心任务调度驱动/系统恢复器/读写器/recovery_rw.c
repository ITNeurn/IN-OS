// recovery_rw.c 系统恢复器专用读写器
// 修复要点(原来这条链是断的):
//   1) 写快照: 原实现 mem_load_pages() 根本不接收缓冲区参数, recovery_buf 清完零就直接
//      落盘 -> 快照内容永远是全零。现在改为 sys_mem_read(pid, vaddr, buf, len) 直读真实任务内存。
//   2) 读快照: 原实现读进 recovery_buf 后调用 mem_flush_all_pages(addr), 同样不传数据
//      -> 恢复丢数据。现在改为 sys_mem_write(pid, vaddr, buf, len) 直写真实任务内存。
//   3) 定义真实快照格式(头部/哈希表/全局哈希/数据区), 与 hash_parser.c 的解析格式对齐,
//      使 "写入 -> 校验 -> 篡改检出 -> 恢复" 能真正闭环。
#ifndef RECOVERY_RW_H
#define RECOVERY_RW_H

// 外部依赖: 系统底层文件读写接口
extern int fs_file_open(const char *path, int mode);
extern int fs_file_read(unsigned int fid, unsigned int offset, unsigned char *buf, int len);
extern int fs_file_write(unsigned int fid, unsigned int offset, unsigned char *buf, int len);
extern void fs_file_close(unsigned int fid);
extern int fs_file_get_size(unsigned int fid);
// 真实任务内存读写
extern int sys_mem_read(unsigned int pid, unsigned long vaddr, unsigned char *buf, int len);
extern int sys_mem_write(unsigned int pid, unsigned long vaddr, unsigned char *buf, int len);
// 哈希链
extern unsigned int rw_hash_calc(unsigned char *data, int data_len);
extern int hash_record_add(unsigned int offset, unsigned int crc_val);
extern int hash_record_get(int idx, unsigned int *out_off, unsigned int *out_crc);
extern unsigned int hash_of_hash_calc(void);
extern int hash_of_hash_verify(unsigned int expect_total_hash);
extern int compare_single_block(int block_idx, unsigned char *data, int len, unsigned int expect_crc, int mode);
// 说明: hash_record_clear() 与 hash_parser_read_header()/snap_header_t 由同翻译单元中
//       先包含的 hash_of_hash.c / hash_parser.c 提供, 此处不重复声明以免类型冲突。

// 文件访问模式常量（与 fs_file_open 配合使用）
#ifndef FONT_READ
#define FONT_READ  0
#endif
#ifndef FONT_WRITE
#define FONT_WRITE 1
#endif

// ---- 快照文件布局 ----
//   0                : 头部 (magic/块数/块大小/哈希表偏移/全局哈希偏移/数据区偏移)
//   256              : 分块哈希表 (每块 8 字节: 区块偏移, CRC32)
//   768              : 全局哈希 (哈希的哈希, 4 字节)
//   1024             : 数据区 (按块连续存放)
#define SNAP_BLOCK_SIZE   4096
#define SNAP_HDR_OFF      0
#define SNAP_HASH_OFF     256
#define SNAP_TOTAL_OFF    768
#define SNAP_DATA_OFF     1024
#define SNAP_MAX_BLOCK    64

static unsigned char recovery_buf[SNAP_BLOCK_SIZE];

// 小端 32 位读写 (逐字节, 规避非对齐访问)
static inline void rec_wr32(unsigned char *p, unsigned int v)
{
    p[0] = (unsigned char)(v & 0xFF); p[1] = (unsigned char)((v >> 8) & 0xFF);
    p[2] = (unsigned char)((v >> 16) & 0xFF); p[3] = (unsigned char)((v >> 24) & 0xFF);
}
static inline unsigned int rec_rd32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

/**
 * @brief 把任务的一段真实内存做快照写入文件 (头部+哈希表+全局哈希+数据)
 * @return 1成功 0失败
 */
int recovery_write_snap(const char *file_path, unsigned int pid, unsigned long vaddr, int total_size)
{
    if(total_size <= 0) return 0;
    int blocks = (total_size + SNAP_BLOCK_SIZE - 1) / SNAP_BLOCK_SIZE;
    if(blocks > SNAP_MAX_BLOCK) blocks = SNAP_MAX_BLOCK;

    int file_id = fs_file_open(file_path, FONT_WRITE);
    if(file_id == 0) return 0;

    hash_record_clear();
    int ok = 1;
    for(int i = 0; i < blocks; i++)
    {
        int len = SNAP_BLOCK_SIZE;
        if((i + 1) * SNAP_BLOCK_SIZE > total_size)
            len = total_size - i * SNAP_BLOCK_SIZE;
        if(len <= 0) break;
        // 从真实任务内存读
        if(!sys_mem_read(pid, vaddr + (unsigned long)i * SNAP_BLOCK_SIZE, recovery_buf, len))
        { ok = 0; break; }
        unsigned int crc = rw_hash_calc(recovery_buf, len);
        hash_record_add((unsigned int)(i * SNAP_BLOCK_SIZE), crc);
        if(fs_file_write(file_id, SNAP_DATA_OFF + (unsigned int)i * SNAP_BLOCK_SIZE, recovery_buf, len) < 0)
        { ok = 0; break; }
    }
    if(!ok) { fs_file_close(file_id); return 0; }

    // 头部
    unsigned char hdr[24];
    rec_wr32(hdr + 0,  0x534E4150u);          // "SNAP"
    rec_wr32(hdr + 4,  (unsigned int)blocks);
    rec_wr32(hdr + 8,  (unsigned int)SNAP_BLOCK_SIZE);
    rec_wr32(hdr + 12, (unsigned int)SNAP_HASH_OFF);
    rec_wr32(hdr + 16, (unsigned int)SNAP_TOTAL_OFF);
    rec_wr32(hdr + 20, (unsigned int)SNAP_DATA_OFF);
    fs_file_write(file_id, SNAP_HDR_OFF, hdr, 24);

    // 分块哈希表
    for(int i = 0; i < blocks; i++)
    {
        unsigned int off = 0, crc = 0;
        if(!hash_record_get(i, &off, &crc)) break;
        unsigned char rec[8];
        rec_wr32(rec + 0, off);
        rec_wr32(rec + 4, crc);
        fs_file_write(file_id, SNAP_HASH_OFF + (unsigned int)i * 8, rec, 8);
    }

    // 全局哈希 (哈希的哈希)
    unsigned char tot[4];
    rec_wr32(tot, hash_of_hash_calc());
    fs_file_write(file_id, SNAP_TOTAL_OFF, tot, 4);

    fs_file_close(file_id);
    return 1;
}

/**
 * @brief 校验快照文件: 逐块 CRC + 全局二次哈希
 * @return 0 全部通过; >0 损坏块/校验失败数; -1 文件或头部不可用
 */
int recovery_verify_snap(const char *file_path)
{
    int file_id = fs_file_open(file_path, FONT_READ);
    if(file_id == 0) return -1;
    snap_header_t h;
    if(!hash_parser_read_header(file_id, &h)) { fs_file_close(file_id); return -1; }
    if(h.magic != 0x534E4150u) { fs_file_close(file_id); return -1; }

    int fails = 0;
    unsigned char rec[8];
    for(int i = 0; i < (int)h.block_count; i++)
    {
        int n = fs_file_read(file_id, h.data_start_offset + (unsigned int)i * h.single_block_size,
                             recovery_buf, (int)h.single_block_size);
        if(n <= 0) { fails++; continue; }
        if(fs_file_read(file_id, h.hash_record_offset + (unsigned int)i * 8, rec, 8) != 8)
        { fails++; continue; }
        unsigned int crc = rec_rd32(rec + 4);
        if(!compare_single_block(i, recovery_buf, n, crc, 0)) fails++;
    }
    // 全局二次哈希
    unsigned char tot[4];
    if(fs_file_read(file_id, h.total_hash_offset, tot, 4) == 4)
    {
        if(!hash_of_hash_verify(rec_rd32(tot))) fails++;
    }
    else fails++;

    fs_file_close(file_id);
    return fails;
}

/**
 * @brief 从快照文件恢复到任务真实内存 (只写回 CRC 校验通过的块)
 * @return 实际恢复字节数
 */
int recovery_load_snap(const char *file_path, unsigned int pid, unsigned long vaddr, int max_load)
{
    int file_id = fs_file_open(file_path, FONT_READ);
    if(file_id == 0) return 0;
    snap_header_t h;
    if(!hash_parser_read_header(file_id, &h)) { fs_file_close(file_id); return 0; }
    if(h.magic != 0x534E4150u) { fs_file_close(file_id); return 0; }

    int restored = 0;
    unsigned char rec[8];
    for(int i = 0; i < (int)h.block_count; i++)
    {
        unsigned long base = (unsigned long)i * h.single_block_size;
        if(max_load > 0 && base >= (unsigned long)max_load) break;
        int len = (int)h.single_block_size;
        if(max_load > 0 && base + (unsigned long)len > (unsigned long)max_load)
            len = max_load - (int)base;
        if(len <= 0) break;
        int n = fs_file_read(file_id, h.data_start_offset + (unsigned int)base, recovery_buf, len);
        if(n <= 0) break;
        // 只恢复校验通过的块, 损坏块跳过
        if(fs_file_read(file_id, h.hash_record_offset + (unsigned int)i * 8, rec, 8) == 8)
        {
            unsigned int crc = rec_rd32(rec + 4);
            if(rw_hash_calc(recovery_buf, n) != crc) continue;
        }
        if(sys_mem_write(pid, vaddr + base, recovery_buf, n) != n) continue;
        restored += n;
    }
    fs_file_close(file_id);
    return restored;
}

/**
 * @brief 获取快照文件总大小
 */
int recovery_get_snap_size(const char *file_path)
{
    int fid = fs_file_open(file_path, FONT_READ);
    if(fid == 0) return -1;
    int size = fs_file_get_size(fid);
    fs_file_close(fid);
    return size;
}

#endif

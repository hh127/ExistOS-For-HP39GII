#include "CrashLog.h"
#include "SystemFs.h"
#include "debug.h"

#include "SysConf.h"   /* OP-019: RAM_BASE / GUEST_RAM_LOGICAL_SIZE for the fault SP check */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

#if FS_TYPE == FS_FATFS
    #include "filesystem/fatfs/ff.h"
#else
    #include "filesystem/littlefs/lfs.h"
#endif

// 崩溃日志存储区域
#define CRASH_LOG_MAX_COUNT 10
#define CRASH_LOG_FILE_PREFIX "crash_"
#define CRASH_LOG_FILE_EXTENSION ".log"
#define CRASH_LOG_DIR "/crash"

// 崩溃日志存储缓冲区
static crash_log_t crash_logs[CRASH_LOG_MAX_COUNT];
static int crash_log_count = 0;
static bool crash_log_initialized = false;

/* OP-019: set once crash_handler() runs.  A fault context must not touch the
   filesystem: FF_FS_REENTRANT makes every volume operation take a
   non-recursive mutex with a 3000 tick timeout (ffsystem.c), so a fault that
   happened while holding it would self-deadlock from the same task. */
static volatile bool crash_log_in_fault = false;
static volatile int crash_handler_active = 0;

/* Loader-reported usable guest RAM, owned by System/core/main.c. */
extern uint32_t OnChipMemorySize;

// 获取当前时间戳
static uint32_t get_timestamp(void) {
    // 这里应该从RTC获取实际时间，暂时使用系统运行时间
    extern uint32_t ll_get_time_ms(void);
    return ll_get_time_ms() / 1000; // 转换为秒
}

// 初始化崩溃日志系统
void crash_log_init(void) {
    if (crash_log_initialized) {
        return;
    }

    /* OP-018: SystemFs owns the mount.  A volume that is not mounted cannot
       hold /crash; stay uninitialized so a later call retries instead of
       claiming the log system works (the old code set the flag anyway and
       silently dropped every crash log for the rest of the boot). */
    if (!SystemFSIsReady()) {
        printf("Crash log system not ready: filesystem is not mounted\n");
        return;
    }
    
    // 清空崩溃日志缓冲区
    memset(crash_logs, 0, sizeof(crash_logs));
    crash_log_count = 0;
    
    // 创建crash目录
#if FS_TYPE == FS_FATFS
    FRESULT res;
    res = f_mkdir(CRASH_LOG_DIR);
    if (res != FR_OK && res != FR_EXIST) {
        printf("Failed to create crash directory: %d\n", res);
        return;
    }
#else
    // LittleFS 目录创建
    lfs_t* lfs = (lfs_t*)GetFsObj();
    int err = lfs_mkdir(lfs, CRASH_LOG_DIR);
    if (err != LFS_ERR_OK && err != LFS_ERR_EXIST) {
        printf("Failed to create crash directory: %d\n", err);
        return;
    }
#endif
    
    crash_log_initialized = true;
    printf("Crash log system initialized\n");
}

// OP-019: copy the stack around an explicitly supplied stack pointer.
// A fault can carry SP=0, a stale value or a pointer past the logical RAM
// window; memcpy() from such an address would fault a second time and lose
// the report.  Return 0 instead of copying when the address is not inside
// the guest RAM window, and clamp the length to the end of that window.
uint32_t crash_log_capture_stack(uint8_t* buffer, uint32_t buffer_size, uint32_t sp) {
    if (!buffer || buffer_size == 0 || sp == 0) {
        return 0;
    }
    if (buffer_size > 256) {
        buffer_size = 256;
    }
    if (sp < (uint32_t)RAM_BASE) {
        return 0;
    }
    uint32_t ram_limit = OnChipMemorySize;
    if (ram_limit == 0 || ram_limit > (uint32_t)GUEST_RAM_LOGICAL_SIZE) {
        ram_limit = (uint32_t)GUEST_RAM_LOGICAL_SIZE;
    }
    uint32_t offset = sp - (uint32_t)RAM_BASE;
    if (offset >= ram_limit) {
        return 0;
    }
    if (buffer_size > ram_limit - offset) {
        buffer_size = ram_limit - offset;
    }
    memcpy(buffer, (const void*)(uintptr_t)sp, buffer_size);
    return buffer_size;
}

// 获取当前栈跟踪（正常上下文：采样当前 SP；故障路径请用 crash_log_capture_stack）
uint32_t crash_log_get_stack_trace(uint8_t* buffer, uint32_t buffer_size) {
    uint32_t sp;
    __asm volatile ("mov %0, sp" : "=r" (sp));
    return crash_log_capture_stack(buffer, buffer_size, sp);
}

// 记录崩溃日志
void crash_log_save(crash_type_t type, const char* file, int line, const char* description, 
                   uint32_t pc, uint32_t lr, uint32_t sp, uint32_t psr, const char* task_name) {
    /* OP-019: crash_log_init() calls f_mkdir(); do not enter the filesystem
       when this runs from a fault context. */
    if (!crash_log_initialized && !crash_log_in_fault) {
        crash_log_init();
    }
    
    // 如果日志已满，删除最旧的日志
    if (crash_log_count >= CRASH_LOG_MAX_COUNT) {
        // 移动所有日志，删除最旧的
        for (int i = 0; i < CRASH_LOG_MAX_COUNT - 1; i++) {
            memcpy(&crash_logs[i], &crash_logs[i + 1], sizeof(crash_log_t));
        }
        crash_log_count--;
    }
    
    // 填充新的崩溃日志
    crash_log_t* log = &crash_logs[crash_log_count];
    memset(log, 0, sizeof(crash_log_t));
    
    log->timestamp = get_timestamp();
    log->type = type;
    log->pc = pc;
    log->lr = lr;
    log->sp = sp;
    log->psr = psr;
    log->line = line;
    
    if (file) {
        strncpy(log->file, file, sizeof(log->file) - 1);
        log->file[sizeof(log->file) - 1] = '\0';
    }
    
    if (description) {
        strncpy(log->description, description, sizeof(log->description) - 1);
        log->description[sizeof(log->description) - 1] = '\0';
    }
    
    if (task_name) {
        strncpy(log->task_name, task_name, sizeof(log->task_name) - 1);
        log->task_name[sizeof(log->task_name) - 1] = '\0';
    }
    
    /* OP-019: sample the stack at the SP the caller captured (faulting frame)
       and validate it against the RAM window before the memcpy(). */
    log->stack_trace_size = crash_log_capture_stack(log->stack_trace, sizeof(log->stack_trace), sp);
    
    bool persisted = false;
    /* OP-019: in a fault context stay out of the filesystem entirely: RAM ring
       plus the serial dump is the evidence; touching the volume could deadlock
       on a lock held by the faulting task or corrupt it mid-write. */
    if (crash_log_in_fault) {
        printf("Crash log kept in RAM (fault context; filesystem not touched)\n");
    } else {
        persisted = crash_log_create_file(log);
    }
    
    crash_log_count++;
    
    printf("Crash log saved: %s (%s)\n", description ? description : "(no description)",
           persisted ? "persisted" : "RAM only");
}

// 创建崩溃日志文件
bool crash_log_create_file(const crash_log_t* log) {
    if (!log || !crash_log_initialized) {
        return false;
    }
    
    char filename[64];
    snprintf(filename, sizeof(filename), "%s/%s%lu%s", 
             CRASH_LOG_DIR, CRASH_LOG_FILE_PREFIX, log->timestamp, CRASH_LOG_FILE_EXTENSION);
    
#if FS_TYPE == FS_FATFS
    FIL file;
    FRESULT res = f_open(&file, filename, FA_CREATE_ALWAYS | FA_WRITE);
    if (res != FR_OK) {
        printf("Failed to create crash log file: %s, error: %d\n", filename, res);
        return false;
    }
    
    // 写入崩溃日志内容
    char buffer[512];
    UINT bytes_written = 0;
    UINT expected = 0;
    
    // 写入头部信息
    snprintf(buffer, sizeof(buffer), 
             "=== ExistOS Crash Log ===\n"
             "Timestamp: %lu\n"
             "Type: %d\n"
             "PC: 0x%08lX\n"
             "LR: 0x%08lX\n"
             "SP: 0x%08lX\n"
             "PSR: 0x%08lX\n"
             "Task: %s\n"
             "File: %s\n"
             "Line: %d\n"
             "Description: %s\n"
             "Stack Trace Size: %lu\n",
             log->timestamp, log->type, log->pc, log->lr, log->sp, log->psr,
             log->task_name, log->file, log->line, log->description, log->stack_trace_size);
    
    /* OP-019: the old code ignored both the result and the byte count; a short
       write means a full volume or a vanished card. */
    expected = (UINT)strlen(buffer);
    res = f_write(&file, buffer, expected, &bytes_written);
    if (res != FR_OK || bytes_written != expected) {
        printf("Failed to write crash log header: %s, error: %d, %u/%u bytes\n",
               filename, res, (unsigned)bytes_written, (unsigned)expected);
        f_close(&file);
        return false;
    }
    
    // 写入栈跟踪数据（十六进制格式）
    if (log->stack_trace_size > 0) {
        res = f_write(&file, "Stack Trace:\n", 13, &bytes_written);
        if (res != FR_OK || bytes_written != 13) {
            printf("Failed to write stack trace header: %s, error: %d\n", filename, res);
            f_close(&file);
            return false;
        }
        
        for (uint32_t i = 0; i < log->stack_trace_size; i += 16) {
            int line_len = snprintf(buffer, sizeof(buffer), "%08lX: ", (uint32_t)(log->sp + i));
            
            for (uint32_t j = 0; j < 16 && (i + j) < log->stack_trace_size; j++) {
                line_len += snprintf(buffer + line_len, sizeof(buffer) - line_len, 
                                    "%02X ", log->stack_trace[i + j]);
            }
            
            line_len += snprintf(buffer + line_len, sizeof(buffer) - line_len, "\n");
            expected = (UINT)line_len;
            res = f_write(&file, buffer, expected, &bytes_written);
            if (res != FR_OK || bytes_written != expected) {
                printf("Failed to write stack trace line: %s, error: %d, %u/%u bytes\n",
                       filename, res, (unsigned)bytes_written, (unsigned)expected);
                f_close(&file);
                return false;
            }
        }
    }
    
    /* OP-019: f_close() alone does not guarantee the data reached the medium;
       sync first and only then claim success. */
    res = f_sync(&file);
    if (res != FR_OK) {
        printf("Failed to sync crash log file: %s, error: %d\n", filename, res);
        f_close(&file);
        return false;
    }

    res = f_close(&file);
    if (res != FR_OK) {
        printf("Failed to close crash log file: %s, error: %d\n", filename, res);
        return false;
    }
#else
    lfs_t* lfs = (lfs_t*)GetFsObj();
    lfs_file_t file;
    
    int err = lfs_file_open(lfs, &file, filename, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (err != LFS_ERR_OK) {
        printf("Failed to create crash log file: %s, error: %d\n", filename, err);
        return false;
    }
    
    // 写入崩溃日志内容
    char buffer[512];
    lfs_ssize_t written = 0;
    lfs_ssize_t expected = 0;
    
    // 写入头部信息
    snprintf(buffer, sizeof(buffer), 
             "=== ExistOS Crash Log ===\n"
             "Timestamp: %lu\n"
             "Type: %d\n"
             "PC: 0x%08lX\n"
             "LR: 0x%08lX\n"
             "SP: 0x%08lX\n"
             "PSR: 0x%08lX\n"
             "Task: %s\n"
             "File: %s\n"
             "Line: %d\n"
             "Description: %s\n"
             "Stack Trace Size: %lu\n",
             log->timestamp, log->type, log->pc, log->lr, log->sp, log->psr,
             log->task_name, log->file, log->line, log->description, log->stack_trace_size);
    
    expected = (lfs_ssize_t)strlen(buffer);
    written = lfs_file_write(lfs, &file, buffer, (lfs_size_t)expected);
    if (written != expected) {
        printf("Failed to write crash log header: %s, error: %d\n", filename, (int)written);
        lfs_file_close(lfs, &file);
        return false;
    }
    
    // 写入栈跟踪数据（十六进制格式）
    if (log->stack_trace_size > 0) {
        written = lfs_file_write(lfs, &file, "Stack Trace:\n", 13);
        if (written != 13) {
            printf("Failed to write stack trace header: %s, error: %d\n", filename, (int)written);
            lfs_file_close(lfs, &file);
            return false;
        }
        
        for (uint32_t i = 0; i < log->stack_trace_size; i += 16) {
            int line_len = snprintf(buffer, sizeof(buffer), "%08lX: ", (uint32_t)(log->sp + i));
            
            for (uint32_t j = 0; j < 16 && (i + j) < log->stack_trace_size; j++) {
                line_len += snprintf(buffer + line_len, sizeof(buffer) - line_len, 
                                    "%02X ", log->stack_trace[i + j]);
            }
            
            line_len += snprintf(buffer + line_len, sizeof(buffer) - line_len, "\n");
            expected = (lfs_ssize_t)line_len;
            written = lfs_file_write(lfs, &file, buffer, (lfs_size_t)expected);
            if (written != expected) {
                printf("Failed to write stack trace line: %s, error: %d\n", filename, (int)written);
                lfs_file_close(lfs, &file);
                return false;
            }
        }
    }
    
    /* OP-019: littlefs needs an explicit sync as well (this branch is currently
       unused because SysConf.h selects FS_FATFS, kept in shape for parity). */
    err = lfs_file_sync(lfs, &file);
    if (err != LFS_ERR_OK) {
        printf("Failed to sync crash log file: %s, error: %d\n", filename, err);
        lfs_file_close(lfs, &file);
        return false;
    }

    err = lfs_file_close(lfs, &file);
    if (err != LFS_ERR_OK) {
        printf("Failed to close crash log file: %s, error: %d\n", filename, err);
        return false;
    }
#endif
    
    printf("Crash log file created: %s\n", filename);
    return true;
}

// 获取崩溃日志数量
int crash_log_get_count(void) {
    return crash_log_count;
}

// 获取崩溃日志
bool crash_log_get(int index, crash_log_t* log) {
    if (!log || index < 0 || index >= crash_log_count) {
        return false;
    }
    
    memcpy(log, &crash_logs[index], sizeof(crash_log_t));
    return true;
}

// 清除所有崩溃日志
void crash_log_clear_all(void) {
    crash_log_count = 0;
    memset(crash_logs, 0, sizeof(crash_logs));
    
    // 删除所有崩溃日志文件
#if FS_TYPE == FS_FATFS
    DIR dir;
    FILINFO fno;
    FRESULT res;
    
    res = f_opendir(&dir, CRASH_LOG_DIR);
    if (res == FR_OK) {
        for (;;) {
            res = f_readdir(&dir, &fno);
            if (res != FR_OK || fno.fname[0] == '\0') break;
            
            if (strncmp(fno.fname, CRASH_LOG_FILE_PREFIX, strlen(CRASH_LOG_FILE_PREFIX)) == 0) {
                char filepath[64];
                snprintf(filepath, sizeof(filepath), "%s/%s", CRASH_LOG_DIR, fno.fname);
                f_unlink(filepath);
            }
        }
        f_closedir(&dir);
    }
#else
    lfs_t* lfs = (lfs_t*)GetFsObj();
    lfs_dir_t dir;
    struct lfs_info info;
    
    int err = lfs_dir_open(lfs, &dir, CRASH_LOG_DIR);
    if (err == LFS_ERR_OK) {
        while (true) {
            err = lfs_dir_read(lfs, &dir, &info);
            if (err <= 0) break;
            
            if (strncmp(info.name, CRASH_LOG_FILE_PREFIX, strlen(CRASH_LOG_FILE_PREFIX)) == 0) {
                char filepath[64];
                snprintf(filepath, sizeof(filepath), "%s/%s", CRASH_LOG_DIR, info.name);
                lfs_remove(lfs, filepath);
            }
        }
        lfs_dir_close(lfs, &dir);
    }
#endif
    
    printf("All crash logs cleared\n");
}

// 系统崩溃处理函数
void crash_handler(crash_type_t type, const char* file, int line, const char* description, ...) {
    /* OP-019: a second fault inside the handler (e.g. printf while the heap is
       already corrupted) must not recurse; park the CPU instead. */
    if (crash_handler_active) {
        while (1) {
            ;
        }
    }
    crash_handler_active = 1;

    /* OP-019: from here on the filesystem is off-limits; the RAM entry plus the
       serial dump below are the evidence (see crash_log_in_fault). */
    crash_log_in_fault = true;

    // 获取当前寄存器值
    uint32_t pc, lr, sp, psr;
    
    __asm volatile ("mov %0, pc" : "=r" (pc));
    __asm volatile ("mov %0, lr" : "=r" (lr));
    __asm volatile ("mov %0, sp" : "=r" (sp));
    // ARM926EJ-S 不支持 PSR 寄存器，设为0
    psr = 0;
    
    // 获取当前任务名称
    char task_name[16] = "Unknown";
    extern TaskHandle_t xTaskGetCurrentTaskHandle(void);
    TaskHandle_t current_task = xTaskGetCurrentTaskHandle();
    if (current_task) {
        extern char* pcTaskGetName(TaskHandle_t xTaskToQuery);
        char* name = pcTaskGetName(current_task);
        if (name) {
            strncpy(task_name, name, sizeof(task_name) - 1);
            task_name[sizeof(task_name) - 1] = '\0';
        }
    }
    
    // 格式化描述信息
    char formatted_desc[128];
    if (description) {
        va_list args;
        va_start(args, description);
        vsnprintf(formatted_desc, sizeof(formatted_desc), description, args);
        va_end(args);
    } else {
        formatted_desc[0] = '\0';
    }
    
    // 保存崩溃日志（故障上下文：只写 RAM，不碰文件系统）
    crash_log_save(type, file, line, formatted_desc, pc, lr, sp, psr, task_name);
    
    // 打印崩溃信息
    printf("\n\n=== SYSTEM CRASH ===\n");
    printf("Type: %d\n", type);
    printf("Description: %s\n", formatted_desc);
    printf("File: %s:%d\n", file ? file : "Unknown", line);
    printf("Task: %s\n", task_name);
    printf("PC: 0x%08lX\n", pc);
    printf("LR: 0x%08lX\n", lr);
    printf("SP: 0x%08lX\n", sp);
    printf("PSR: 0x%08lX\n", psr);
    printf("===================\n\n");
    
    // 系统挂起
    while (1) {
        // 系统崩溃后挂起
        // ARM926EJ-S 不支持 WFI 指令，使用空循环
        ;
    }
}

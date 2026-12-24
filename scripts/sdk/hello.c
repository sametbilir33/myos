#include "myos_sdk.h"

int main(void)
{
    struct myos_utsname u;
    struct myos_sysinfo info;

    sdk_print("[USER ELF64] Merhaba Ring 3! PID=");
    sdk_print_dec((uint64_t)sys_getpid());
    sdk_print(" CPU=");
    sdk_print_dec((uint64_t)sys_getcpu());
    sdk_print("\n");

    if (sys_uname(&u) == 0) {
        sdk_print("[USER ELF64] OS: ");
        sdk_print(u.sysname);
        sdk_print(" ");
        sdk_print(u.release);
        sdk_print(" (");
        sdk_print(u.version);
        sdk_print(")\n");
    }

    if (sys_sysinfo(&info) == 0) {
        sdk_print("[USER ELF64] CPUs=");
        sdk_print_dec(info.online_cpus);
        sdk_print("/");
        sdk_print_dec(info.cpu_count);
        sdk_print(" FreeRAM=");
        sdk_print_dec(info.free_ram_bytes / (1024 * 1024));
        sdk_print(" MiB\n");
    }

    /* Test mmap/munmap syscall */
    char *page = (char *)sys_mmap(NULL, 4096, 3); /* PROT_READ | PROT_WRITE */
    if ((uint64_t)(uintptr_t)page != (uint64_t)-1) {
        page[0] = 'O';
        page[1] = 'K';
        page[2] = '\0';
        sdk_print("[USER ELF64] mmap test: ");
        sdk_print(page);
        sdk_print("\n");
        sys_munmap(page, 4096);
    }

    /* Open a compositor window from Ring 3! */
    uint32_t win = sys_gui_win_create(240, 140, 260, 120, "ELF64 Ring3 App");
    if (win != 0) {
        sdk_print("[USER ELF64] GUI window created, id=");
        sdk_print_dec(win);
        sdk_print("\n");
        sys_sleep_ms(1500);
        sys_gui_win_move(win, 300, 170);
        sys_sleep_ms(1500);
        sys_gui_win_destroy(win);
    }

    sdk_print("[USER ELF64] Exiting cleanly with code 0\n");
    return 0;
}

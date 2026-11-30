#include <FreeRTOS.h>
#include <task.h>
#include <stdio.h>
#include "platform/stdio.h"
#include "platform/panic.h"
#include "hardware/sctrl.h"
#include "soc/sctrl.h"
#include "soc/wdt.h"
#include "hardware/wdt.h"
#include "hardware/random.h"
#include "utils/busy_wait.h"
#include "utils/ring_buffer.h"

#include "app/main_task.h"
#include "app/camera_web.h"
#include "app/keys.h"
#include "app/status_led.h"
#include "shell_handlers.h"
#include "app/version.h"


#define count_of(x) (sizeof(x) / sizeof(x[0]))


/*-----------------------------------------------------------*/
// Watchdog task

static StaticTask_t wdtTaskTCB;
static StackType_t wdtTaskStack[256];
extern volatile TickType_t pc_main_heartbeat;
extern volatile uint32_t pc_boot_stage;
uint32_t pc_boot_charge=0,pc_boot_retention=0,pc_boot_clock=0,pc_boot_wdt=0;
volatile uint32_t pc_watchdog_stale=0;
static void boot_step(unsigned stage,const char *label){
    pc_boot_stage=stage;
    printf("[T7 boot] %u %s\r\n",stage,label);
}

static __dead2 void vTaskWdt(__unused void *pvParams) {
    wdt_down();
    wdt_set(8000);
    wdt_up();
    for (;;) {
        // Main service normally sleeps for up to 60 s. Allow 180 s for retries.
        // Do not deliberately reset while an SD job owns the camera.
        TickType_t age=xTaskGetTickCount()-pc_main_heartbeat;
        if(age>=pdMS_TO_TICKS(180000)&&!camera_sd_busy()){
            pc_watchdog_stale=1;
            printf("[T7 watchdog] main service stalled; allowing watchdog reset\r\n");
            // Do not spin or disable interrupts; WDT keeps its independent clock.
            while(true)vTaskDelay(pdMS_TO_TICKS(1000));
        }
        wdt_ping();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void uart_health(void *arg) {
    (void)arg;
    uint32_t seen=pc_uart_failures();
    unsigned interval=0;
    for(;;){
        vTaskDelay(pdMS_TO_TICKS(1000));
        camera_power_poll();
        if(++interval>=10){
            interval=0;
            uint32_t current=pc_uart_failures();
            if(current!=seen){seen=current;pc_uart_recover();}
        }
    }
}
/*-----------------------------------------------------------*/
// Shell task

static StaticTask_t shellTaskTCB;
static StackType_t  shellTaskStack[configMINIMAL_STACK_SIZE * 6];

static void print_welcome() {
    printf("\r\n");
    printf("Shell is ready");
    printf("\r\n\n");
}

static inline bool is_connected() { return true; }

static __dead2 void vTaskShell(void *pvParams) {
    auto *shell = static_cast<Shell *>(pvParams);

    await_main_task_ready(1000);

    for (;;) {
        print_welcome();

        shell->reset();
        shell->start();

        while (is_connected()) {
            int c = getchar();
            if (c < 0) {
                vTaskDelay(pdMS_TO_TICKS(5));
            } else {
                shell->update(c);
            }
        }
    }
}

/*-----------------------------------------------------------*/

// TEST 5: synchronous bounded UART, no interrupt TX ring.

int main() {
    pc_boot_charge=hw_sctrl->charge_status.v;
    pc_boot_retention=hw_sctrl->sw_retention.v;
    pc_boot_clock=hw_sctrl->ctrl.v;
    pc_boot_wdt=hw_wdt->ctrl.v;
    trng_enable();
    wdt_down();
    wdt_set(8000);

    setvbuf(stdout, nullptr, _IONBF, 0);
    platform_stdio_init();
    // No TX ring: removes the queued-TX/IRQ dependency from camera logging.
    print_version();
    printf("[T7 boot] raw charge=%08lx retention=%08lx clock=%08lx wdt=%08lx\r\n",
        (unsigned long)pc_boot_charge,(unsigned long)pc_boot_retention,
        (unsigned long)pc_boot_clock,(unsigned long)pc_boot_wdt);
    boot_step(1,"sctrl init");
    sctrl_init();
    boot_step(2,"set CPU 120 MHz");
    sctrl_set_cpu_freq_hz(CPU_FREQ_120_MHZ);
    busy_wait_ms(10);
    boot_step(3,"clock ready");

    // Outlives main() on the SVC stack: vTaskStartScheduler() never returns, so the
    // SVC stack pointer freezes below this frame and exception frames grow away
    // from it.
    Shell console(shell_handlers);

    // clang-format off
    xTaskCreateStatic(
        vTaskShell,
        "shell",
        count_of(shellTaskStack),
        &console,
        configMAX_PRIORITIES - 2,
        shellTaskStack,
        &(shellTaskTCB)
    );
    // clang-format on

    boot_step(4,"create services");
    main_task_start();
    status_led_start();
    keys_start();

    // clang-format off
    xTaskCreateStatic(
        vTaskWdt,
        "watchdog",
        count_of(wdtTaskStack),
        nullptr,
        configMAX_PRIORITIES - 4,
        wdtTaskStack,
        &(wdtTaskTCB)
    );
    // clang-format on

    xTaskCreate(uart_health,"uart_health",512,nullptr,tskIDLE_PRIORITY+1,nullptr);
    boot_step(5,"scheduler start");
    vTaskStartScheduler();

    panic("Scheduler complete\r\n");

    return 0;
}

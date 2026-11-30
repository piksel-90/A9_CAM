#include <FreeRTOS.h>
#include <task.h>
#include <stdio.h>
#include "platform/stdio.h"
#include "platform/panic.h"
#include "hardware/sctrl.h"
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
static StackType_t  wdtTaskStack[48];

static __dead2 void vTaskWdt(__unused void *pvParams) {
    wdt_down();
    wdt_set(2000);
    wdt_up();

    for (;;) {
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
    trng_enable();
    wdt_down();
    wdt_set(2000);

    setvbuf(stdout, nullptr, _IONBF, 0);
    platform_stdio_init();
    // No TX ring: removes the queued-TX/IRQ dependency from camera logging.
    print_version();

    sctrl_init();
    // TEST 6: DPLL 480 MHz / 3, HCLK 80 MHz. No runtime clock switching.
    sctrl_set_cpu_freq_hz(CPU_FREQ_160_MHZ);

    busy_wait_ms(10);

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
    vTaskStartScheduler();

    panic("Scheduler complete\r\n");

    return 0;
}

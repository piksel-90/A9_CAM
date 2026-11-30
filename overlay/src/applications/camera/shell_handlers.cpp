#include "shell_handlers.h"
#include <stdio.h>
#include <string.h>
#include "app/camera_web.h"

#include "shell/commands_common.h"
#include "shell/commands_platform.h"
#include "shell/commands_freertos.h"
#include "shell/commands_beken.h"
#include "shell/commands_wifi.h"
#include "shell/commands_telnet.h"
#include "shell/commands_flash_kv.h"
#include "shell/Shell.h"
#include "app/config.h"
#include "app/main_task.h"
#include "app/version.h"


static int help(__unused int intc, __unused const char *argv[]) {
    print_command_help(shell_handlers);
    return 0;
}

static int version(__unused int argc, __unused const char *argv[]) {
    print_version();
    return 0;
}

static int command_config_reset(__unused int argc, __unused const char *argv[]) {
    const int err = config_reset();
    if (err) {
        printf("config reset failed: %d\r\n", err);
        return 1;
    }
    main_task_config_changed();
    const uint8_t *mac = g_config.mac;
    printf("config reset, MAC: %02x:%02x:%02x:%02x:%02x:%02x\r\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return 0;
}


static int power_status_command(__unused int argc,__unused const char *argv[]){
    CameraPowerState p=camera_power_status();
    const char *names[]={"ready","standby","timed standby","shutdown (USB still powered)"};
    printf("Power: %s; %s; remaining %u s\r\n",names[p.mode],p.draining?"stopping camera/SD":"no pending camera/SD stop",p.seconds_left);
    return 0;
}
static int power_command(int argc,const char *argv[]){
    unsigned mode=PC_POWER_READY;
    uint32_t sec=0;
    if(strcmp(argv[0],"standby")==0)mode=PC_POWER_STANDBY;
    else if(strcmp(argv[0],"shutdown")==0||strcmp(argv[0],"poweroff")==0)mode=PC_POWER_SHUTDOWN;
    else if(strcmp(argv[0],"sleep")==0){
        mode=PC_POWER_SLEEP;
        if(argc!=2||!argv[1][0])goto usage;
        for(const char *p=argv[1];*p;p++){
            if(*p<'0'||*p>'9'||sec>8640)goto usage;
            sec=sec*10u+static_cast<unsigned>(*p-'0');
        }
        if(!sec||sec>86400)goto usage;
    }
    if(mode!=PC_POWER_SLEEP&&argc!=1)goto usage;
    if(!camera_power_request(mode,sec)){
        printf("Power request refused: wait for camera/SD to stop\r\n");return 1;
    }
    power_status_command(0,nullptr);
    if(mode==PC_POWER_READY)printf("Reconnect HTTP/VLC or start a new recording manually\r\n");
    if(mode==PC_POWER_SHUTDOWN)printf("Not electrical power-off. Wait for power_status; check SD result before unplugging.\r\n");
    return 0;
usage:
    printf("Usage: standby | wake | shutdown | sleep <1..86400 seconds>\r\n");return 1;
}

const Shell::Handler shell_handlers[] = {
    {"help", help, "list the commands"},
    {"version", version, "print firmware version"},
    {"reboot", command_reboot, "perform reboot"},
    {"dump32", command_dump32, "32-bit word dump of memory: [addr]"},
    {"flash_dump", command_flash_dump, "hex dump flash: <addr> [size]"},
    {"chip_id", command_chip_id, "print chip and device IDs"},
    {"partitions", command_partitions, "find and print partitions table"},
    {"stack", command_stack, "mode stacks: address, size and usage"},
    {"tasks", command_tasks, "FreeRTOS tasks: state, stack and CPU use"},
    {"free", command_free, "heap statistics"},
    {"uptime", command_uptime, "time since boot"},
    {"date",command_date, "UTC date and time; -s to set"},
    {"go", command_jump, "jump to address: <addr|app|iram|bootloader>"},
    {"kv", command_flash_kv, "flash key-value store: <dump|erase>"},
    {"config_reset", command_config_reset, "reset the camera settings to defaults"},
    {"wifi", command_wifi, "Wi-Fi control; see wifi help"},
    {"ping", command_ping, "ICMP echo: <ip> [-c N] [-W ms]"},
    {"nslookup", command_nslookup, "DNS lookup: <name>"},
    {"connect", command_connect, "TCP client: <ip>:<port> [text]"},
    {"exit", command_telnet_exit, "close the Telnet session"},
    {"i2c", command_i2c, "I2C control; see i2c --help"},
    {"gpio", command_gpio, "GPIO control; run gpio for usage"},
    {"cpu_speed", command_cpu_speed, nullptr},
    {"standby", power_command, "stop camera and recording; retain Wi-Fi"},
    {"wake", power_command, "allow camera sessions again"},
    {"shutdown", power_command, "safe camera/SD stop before unplugging USB"},
    {"poweroff", power_command, "alias for shutdown; not electrical off"},
    {"sleep", power_command, "timed standby: <seconds 1..86400>"},
    {"power_status", power_status_command, "power mode and pending camera/SD stop"},
    // required at the end
    {nullptr, nullptr, nullptr},
};

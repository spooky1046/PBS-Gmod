// Windows slows a program down that has no window in front (it runs on the slow cores). The test
// programs measure times, so they ask not to be. (A file of its own: windows.h defines near and far.)
#include <windows.h>

void AskForFullSpeed()
{
    PROCESS_POWER_THROTTLING_STATE full{};
    full.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    full.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    full.StateMask = 0;
    SetProcessInformation( GetCurrentProcess(), ProcessPowerThrottling, &full, sizeof( full ) );
}

#include <Base.h>
#include <Library/LKEnvLib.h>
#include <Library/QcomPlatformMmcClockOverrideLib.h>
#include <Chipset/mmc_sdhci.h>

UINT32 LibQcomPlatformMmcTranslateClockRate(UINT32 freq)
{
    if(freq == MMC_CLK_96MHZ)
    {
        return 100000000;
    }
    else if(freq == MMC_CLK_400MHZ)
    {
        return 384000000;
    }
    else if(freq == MMC_CLK_192MHZ)
    {
        return 200000000;
    }
    else if(freq == MMC_CLK_50MHZ)
    {
        /*
         * MMC_CLK_50MHZ is 49152000 (an MSM8905/8909 rate); the MSM8974 SDCC
         * rate table has 50000000 and would reject it. Without this mapping the
         * clock set fails and the controller is left unclocked.
         */
        return 50000000;
    }

    return freq;
}

#include <Base.h>
#include <Library/LKEnvLib.h>
#include <Library/QcomClockLib.h>
#include <Library/QcomPlatformMmcLib.h>
#include <Library/QcomPlatformMmcClockOverrideLib.h>
#include <Chipset/mmc_sdhci.h>

VOID LibQcomPlatformMmcClockInit(UINT32 interface)
{
  CHAR8 clk_name[64];
  INTN ret;

  snprintf(clk_name, sizeof(clk_name), "sdc%u_iface_clk", interface);

  /* enable interface clock */
  ret = gClock->clk_get_set_enable(clk_name, 0, 1);
  if(ret)
  {
    DEBUG((EFI_D_ERROR, "failed to set sdc%u_iface_clk ret = %d\n", interface, ret));
    ASSERT(0);
  }

  /*
   * The controller's free running (FF) clock and its sleep calibration clock
   * come from the CDCCAL branches. With the FF clock gated the SDHCI
   * "software reset for all" never completes on MSM8974 - the symptom is
   * "sdhci reset failed for: 1" right after the interface clock is enabled,
   * with the controller otherwise responding (its capabilities register reads
   * back fine). The MSM8905 SoC does not need this, which is why the inherited
   * sequence only enabled the interface clock. LK enables both branches when
   * it brings SDCC up.
   */
  snprintf(clk_name, sizeof(clk_name), "gcc_sdcc%u_cdccal_ff_clk", interface);
  ret = gClock->clk_get_set_enable(clk_name, 0, 1);
  if(ret)
  {
    DEBUG((EFI_D_WARN, "no %a on this SoC (continuing) ret = %d\n", clk_name, ret));
  }

  snprintf(clk_name, sizeof(clk_name), "gcc_sdcc%u_cdccal_sleep_clk", interface);
  ret = gClock->clk_get_set_enable(clk_name, 0, 1);
  if(ret)
  {
    DEBUG((EFI_D_WARN, "no %a on this SoC (continuing) ret = %d\n", clk_name, ret));
  }
}

VOID LibQcomPlatformMmcClockConfig(UINT32 interface, UINT32 freq)
{
  INTN ret = 0;
  CHAR8 clk_name[64];

  freq = LibQcomPlatformMmcTranslateClockRate(freq);

  snprintf(clk_name, sizeof(clk_name), "sdc%u_core_clk", interface);

  ret = gClock->clk_get_set_enable(clk_name, freq, 1);
  if(ret)
  {
    DEBUG((EFI_D_ERROR, "failed to set sdc%u_core_clk @%u ret = %d\n", interface, freq, ret));
    ASSERT(0);
  }
}

VOID LibQcomPlatformMmcClockConfigCdc(UINT32 interface)
{

}

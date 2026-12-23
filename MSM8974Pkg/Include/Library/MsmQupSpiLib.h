/** @file
  Polled BLSP1 QUP4 SPI controller (MSM8974).

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef __MSM_QUP_SPI_LIB_H__
#define __MSM_QUP_SPI_LIB_H__

/**
  Bring the QUP4 controller up: AHB + SPI apps clocks, QUP and SPI mini-core
  register init, controller left in the reset state.

  @retval TRUE   Controller answered and reached the reset state.
  @retval FALSE  Controller did not respond.
**/
BOOLEAN
EFIAPI
MsmQupSpiInit (
  VOID
  );

/**
  @return Raw content of the QUP hardware version register.
**/
UINT32
EFIAPI
MsmQupSpiHwVersion (
  VOID
  );

/**
  @return Raw content of the QUP state register.
**/
UINT32
EFIAPI
MsmQupSpiState (
  VOID
  );


/**
  Mux GPIO16..19 (MOSI/MISO/CS/CLK) to the BLSP1 QUP4 SPI function.
**/
VOID
EFIAPI
MsmQupSpiConfigurePins (
  VOID
  );

/**
  Write a block of bytes through the QUP SPI link (block mode, polled).
**/
BOOLEAN
EFIAPI
MsmQupSpiWrite (
  IN CONST UINT8  *Buffer,
  IN UINT32       Length
  );

/**
  @return Raw QUP_OPERATIONAL register.
**/
UINT32
EFIAPI
MsmQupSpiOperational (
  VOID
  );

/**
  @return Raw QUP_ERROR_FLAGS register.
**/
UINT32
EFIAPI
MsmQupSpiErrorFlags (
  VOID
  );

#endif /* __MSM_QUP_SPI_LIB_H__ */

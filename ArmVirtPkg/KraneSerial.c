// SPDX-License-Identifier: BSD-2-Clause-Patent
// Use the console selected by the small handoff DT. MT8183 UART0 has
// 4-byte register spacing. QEMU virt supplies an already enabled PL011.
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/PlatformHookLib.h>
#include <Library/SerialPortLib.h>

#define MTK   0x11002000U
#define VIRT  0x09000000U
#define UART  ((UINTN)PcdGet64 (PcdSerialRegisterBase))

RETURN_STATUS EFIAPI
SerialPortInitialize (VOID)
{
  RETURN_STATUS Status = PlatformHookSerialPortInitialize ();
  if (RETURN_ERROR (Status)) {
    return Status;
  }
  if (UART == VIRT) {
    return RETURN_SUCCESS;
  }
  if (UART != MTK) {
    return RETURN_UNSUPPORTED;
  }
  // 26 MHz / (16 * 14), low speed, 8N1. Keep existing FIFO contents.
  MmioWrite8 (MTK + 0x0c, 3);
  MmioWrite8 (MTK + 4, 0);
  MmioWrite8 (MTK + 0x10, 3);
  MmioWrite8 (MTK + 0x24, 0);
  MmioWrite8 (MTK + 0x0c, 0x83);
  MmioWrite8 (MTK, 14);
  MmioWrite8 (MTK + 4, 0);
  MmioWrite8 (MTK + 0x0c, 3);
  MmioWrite8 (MTK + 8, 1);
  return RETURN_SUCCESS;
}

BOOLEAN EFIAPI
SerialPortPoll (VOID)
{
  if (UART == VIRT) {
    return (MmioRead32 (VIRT + 0x18) & BIT4) == 0;
  }
  return UART == MTK && (MmioRead8 (MTK + 0x14) & BIT0) != 0;
}

UINTN EFIAPI
SerialPortWrite (UINT8 *Buffer, UINTN Count)
{
  UINTN Index;
  for (Index = 0; Index < Count; Index++) {
    if (UART == VIRT) {
      while ((MmioRead32 (VIRT + 0x18) & BIT5) != 0) {
        CpuPause ();
      }
      MmioWrite32 (VIRT, Buffer[Index]);
    } else if (UART == MTK) {
      while ((MmioRead8 (MTK + 0x14) & BIT5) == 0) {
        CpuPause ();
      }
      MmioWrite8 (MTK, Buffer[Index]);
    } else {
      return Index;
    }
  }
  return Count;
}

UINTN EFIAPI
SerialPortRead (UINT8 *Buffer, UINTN Count)
{
  UINTN Index;
  for (Index = 0; Index < Count; Index++) {
    while (!SerialPortPoll ()) {
      CpuPause ();
    }
    Buffer[Index] = UART == VIRT ? (UINT8)MmioRead32 (VIRT) : MmioRead8 (MTK);
  }
  return Count;
}

RETURN_STATUS EFIAPI
SerialPortGetControl (UINT32 *Control)
{
  *Control = SerialPortPoll () ? 0 : EFI_SERIAL_INPUT_BUFFER_EMPTY;
  if ((UART == VIRT && (MmioRead32 (VIRT + 0x18) & BIT7)) ||
      (UART == MTK && (MmioRead8 (MTK + 0x14) & BIT6))) {
    *Control |= EFI_SERIAL_OUTPUT_BUFFER_EMPTY;
  }
  return RETURN_SUCCESS;
}

RETURN_STATUS EFIAPI
SerialPortSetControl (UINT32 Control)
{
  return Control == 0 ? RETURN_SUCCESS : RETURN_UNSUPPORTED;
}

RETURN_STATUS EFIAPI
SerialPortSetAttributes (UINT64 *Baud, UINT32 *Depth, UINT32 *Timeout,
                         EFI_PARITY_TYPE *Parity, UINT8 *Bits, EFI_STOP_BITS_TYPE *Stop)
{
  if ((*Baud && *Baud != 115200) || (*Bits && *Bits != 8) ||
      (*Stop && *Stop != OneStopBit) || (*Parity && *Parity != NoParity)) {
    return RETURN_UNSUPPORTED;
  }
  *Baud = 115200;
  *Depth = 1;
  *Bits = 8;
  *Parity = NoParity;
  *Stop = OneStopBit;
  return RETURN_SUCCESS;
}

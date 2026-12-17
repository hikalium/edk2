// SPDX-License-Identifier: BSD-2-Clause-Patent
// SC7180 QUPv3 wrap 1, engine 2. The stock firmware loads the UART protocol.
// One character per FIFO word as on the coreboot console. PL011 is for QEMU.
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/PlatformHookLib.h>
#include <Library/SerialPortLib.h>

#define GENI  0x00A88000U
#define VIRT  0x09000000U
STATIC UINTN TraceUart (VOID)
{
  UINT64 Id;
  UINTN Port = (UINTN)PcdGet64 (PcdSerialRegisterBase);
  if (Port) { return Port; }
  __asm__ volatile ("mrs %0, midr_el1" : "=r"(Id));
  return ((Id >> 4) & 0xfff) == 0xd07 ? VIRT : GENI;
}
#define UART TraceUart ()
#define STATUS     (GENI + 0x040)
#define TX_LENGTH  (GENI + 0x270)
#define TX_COMMAND (GENI + 0x600)
#define RX_COMMAND (GENI + 0x630)
#define TX_FIFO    (GENI + 0x700)
#define RX_FIFO    (GENI + 0x780)
#define RX_STATUS  (GENI + 0x804)
#define START      BIT27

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
  if ((UART != GENI) || (((MmioRead32 (GENI + 0x68) >> 8) & 0xff) != 2)) {
    return RETURN_UNSUPPORTED;
  }
  if ((MmioRead32 (STATUS) & BIT12) == 0) {
    // coreboot may have loaded the QUP firmware with its console disabled.
    // Match its 19.2 MHz XO / 16 / 10 setting for the AP debug port.
    MmioWrite32 (GENI + 0x048, 0xa1);
    MmioWrite32 (GENI + 0x04c, 0xa1);
    MmioWrite32 (GENI + 0x80c, 4);
    MmioWrite32 (GENI + 0x810, 8);
    MmioWrite32 (GENI + 0x814, 12);
    MmioWrite32 (GENI + 0x268, 8);
    MmioWrite32 (GENI + 0x28c, 8);
    MmioWrite32 (GENI + 0x2a4, 0);
    MmioWrite32 (GENI + 0x2a8, 0);
    MmioWrite32 (GENI + 0x25c, BIT1);  // Ignore CTS
    MmioWrite32 (GENI + 0x280, 0);
    MmioWrite32 (GENI + 0x26c, 0);
    MmioWrite32 (GENI + 0x294, 220);
    MmioWrite32 (GENI + 0x260, 0x0e | (0x10e << 10));
    MmioWrite32 (GENI + 0x264, 0x20e | (0x30f << 10));
    MmioWrite32 (GENI + 0x284, 0xf);
    MmioWrite32 (GENI + 0x288, 0);
    MmioWrite32 (RX_COMMAND, START);
  }
  return RETURN_SUCCESS;
}

BOOLEAN EFIAPI
SerialPortPoll (VOID)
{
  if (UART == VIRT) {
    return (MmioRead32 (VIRT + 0x18) & BIT4) == 0;
  }
  return UART == GENI && (MmioRead32 (RX_STATUS) & 0x01ffffff) != 0;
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
    } else if (UART == GENI) {
      UINTN Tries = 1000000;
      while ((MmioRead32 (STATUS) & BIT0) != 0) {
        if (--Tries == 0) {
          return Index;
        }
        CpuPause ();
      }
      MmioWrite32 (TX_LENGTH, 1);
      MmioWrite32 (TX_COMMAND, START);
      MmioWrite32 (TX_FIFO, Buffer[Index]);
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
    Buffer[Index] = (UINT8)MmioRead32 (UART == VIRT ? VIRT : RX_FIFO);
  }
  return Count;
}

RETURN_STATUS EFIAPI
SerialPortGetControl (UINT32 *Control)
{
  *Control = SerialPortPoll () ? 0 : EFI_SERIAL_INPUT_BUFFER_EMPTY;
  if ((UART == VIRT && (MmioRead32 (VIRT + 0x18) & BIT7)) ||
      (UART == GENI && !(MmioRead32 (STATUS) & BIT0))) {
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

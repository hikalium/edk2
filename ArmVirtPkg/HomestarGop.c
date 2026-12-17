// SPDX-License-Identifier: BSD-2-Clause-Patent
// A single scanout mode. The panel and DSI/eDP link belong to coreboot.
#include <Uefi.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FrameBufferBltLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define FB_BASE  0xB8000000U
#define WIDTH    1920
#define HEIGHT   1080
#define FB_SIZE  (WIDTH * HEIGHT * 4)
STATIC_ASSERT (FB_SIZE <= 0x7ff000, "Panel must not overlap handoff marker");

STATIC FRAME_BUFFER_CONFIGURE  *mBlt;
STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  mInfo = {
  0, WIDTH, HEIGHT, PixelBlueGreenRedReserved8BitPerColor, { 0, 0, 0, 0 }, WIDTH
};
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE  mMode = {
  1, 0, &mInfo, sizeof (mInfo), FB_BASE, FB_SIZE
};

#pragma pack (1)
STATIC struct {
  VENDOR_DEVICE_PATH          Panel;
  EFI_DEVICE_PATH_PROTOCOL    End;
} mPath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0x455c637e, 0x95ac, 0x448c, { 0xa8, 0xf9, 0x64, 0x66, 0xb8, 0x52, 0x77, 0x54 } }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};
#pragma pack ()

STATIC EFI_STATUS EFIAPI
Query (EFI_GRAPHICS_OUTPUT_PROTOCOL *This, UINT32 Mode, UINTN *Size,
       EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **Info)
{
  if ((This == NULL) || (Mode != 0) || (Size == NULL) || (Info == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *Size = sizeof (mInfo);
  *Info = AllocateCopyPool (*Size, &mInfo);
  return (*Info != NULL) ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}

STATIC EFI_STATUS EFIAPI
Set (EFI_GRAPHICS_OUTPUT_PROTOCOL *This, UINT32 Mode)
{
  if (Mode != 0) {
    return EFI_UNSUPPORTED;
  }

  ZeroMem ((VOID *)(UINTN)FB_BASE, FB_SIZE);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
Blt (EFI_GRAPHICS_OUTPUT_PROTOCOL *This, EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Buffer,
     EFI_GRAPHICS_OUTPUT_BLT_OPERATION Operation, UINTN Sx, UINTN Sy, UINTN Dx,
     UINTN Dy, UINTN Width, UINTN Height, UINTN Delta)
{
  if ((Operation >= EfiGraphicsOutputBltOperationMax) ||
      ((Buffer == NULL) && (Operation != EfiBltVideoToVideo))) {
    return EFI_INVALID_PARAMETER;
  }

  return FrameBufferBlt (mBlt, Buffer, Operation, Sx, Sy, Dx, Dy, Width, Height, Delta);
}

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  mGop = { Query, Set, Blt, &mMode };

EFI_STATUS EFIAPI
HomestarGopEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_HANDLE  Handle = NULL;
  UINTN       Bytes = 0;
  EFI_STATUS  Status;

  // A failed EDID read or link setup must leave the serial console usable.
  if (*(volatile UINT32 *)(UINTN)(FB_BASE + 0x7ff000) != SIGNATURE_32 ('H', 'F', 'S', '1')) {
    return EFI_NOT_FOUND;
  }

  Status = FrameBufferBltConfigure ((VOID *)(UINTN)FB_BASE, &mInfo, NULL, &Bytes);
  if (Status != RETURN_BUFFER_TOO_SMALL) {
    return EFI_DEVICE_ERROR;
  }

  mBlt = AllocatePool (Bytes);
  if (mBlt == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = FrameBufferBltConfigure ((VOID *)(UINTN)FB_BASE, &mInfo, mBlt, &Bytes);
  if (!EFI_ERROR (Status)) {
    Set (&mGop, 0);
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &Handle, &gEfiDevicePathProtocolGuid, &mPath,
                    &gEfiGraphicsOutputProtocolGuid, &mGop, NULL);
  }

  if (EFI_ERROR (Status)) {
    FreePool (mBlt);
  }

  return Status;
}

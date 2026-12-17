// SPDX-License-Identifier: BSD-2-Clause-Patent
// Opt-in, AP UART only. Never interpret a received name as a device path.
#include <Uefi.h>
#include <Guid/FileInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#define BOOT_FILE L"BOOTAA64.EFI"
#define STAGE L"HSFILE.TMP"
#define MAX_BYTES (8 * 1024 * 1024)
#define RW (EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE)
#define HEADER 24
#define CHUNK 256

STATIC BOOLEAN
IsUsb (EFI_HANDLE Handle)
{
  EFI_DEVICE_PATH_PROTOCOL *Node = DevicePathFromHandle (Handle);
  while (Node != NULL && !IsDevicePathEnd (Node)) {
    if (DevicePathType (Node) == MESSAGING_DEVICE_PATH && DevicePathSubType (Node) == MSG_USB_DP) {
      return TRUE;
    }
    Node = NextDevicePathNode (Node);
  }
  return FALSE;
}

STATIC EFI_STATUS
FindBootDir (EFI_FILE_PROTOCOL **Result)
{
  EFI_HANDLE *Handles;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL *Root, *Dir, *Probe;
  UINTN Count;
  EFI_STATUS Status;
  *Result = NULL;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  for (UINTN I = 0; I < Count; I++) {
    if (!IsUsb (Handles[I]) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }
    Status = Root->Open (Root, &Dir, L"\\EFI\\BOOT", EFI_FILE_MODE_READ, 0);
    Root->Close (Root);
    if (EFI_ERROR (Status)) {
      continue;
    }
    Status = Dir->Open (Dir, &Probe, BOOT_FILE, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR (Status)) {
      Dir->Close (Dir);
      continue;
    }
    Probe->Close (Probe);
    if (*Result != NULL) {
      Dir->Close (Dir);
      (*Result)->Close (*Result);
      *Result = NULL;
      FreePool (Handles);
      Print (L"Multiple bootable USB volumes. Connect only one.\r\n");
      return EFI_NO_MAPPING;
    }
    *Result = Dir;
  }
  FreePool (Handles);
  return *Result == NULL ? EFI_NOT_FOUND : EFI_SUCCESS;
}

// Stop the terminal driver's input poller for one short, solicited frame.
// Release TPL between frames and before any file or console operation.
STATIC EFI_STATUS
Frame (UINT32 Offset, UINT8 *Data, UINTN Size)
{
  CHAR8 Prompt[32];
  UINT8 C;
  EFI_STATUS Status = EFI_SUCCESS;
  UINTN Len = AsciiSPrint (Prompt, sizeof Prompt, "\r\nHS1 NEXT %08x\r\n", Offset);
  EFI_TPL Old = gBS->RaiseTPL (TPL_NOTIFY);
  if (SerialPortWrite ((UINT8 *)Prompt, Len) != Len) {
    Status = EFI_DEVICE_ERROR;
    goto Done;
  }
  UINTN Budget = 100000;
  for (UINTN I = 0; I < 2 * Size; I++) {
    while (!SerialPortPoll ()) {
      if (--Budget == 0) {
        Status = EFI_TIMEOUT;
        goto Done;
      }
      gBS->Stall (20);
    }
    if (SerialPortRead (&C, 1) != 1) {
      Status = EFI_DEVICE_ERROR;
      goto Done;
    }
    if (C >= '0' && C <= '9') {
      C -= '0';
    } else if (C >= 'a' && C <= 'f') {
      C = C - 'a' + 10;
    } else {
      Status = EFI_ABORTED;
      goto Done;
    }
    if (I & 1) {
      Data[I/2] |= C;
    } else {
      Data[I/2] = C << 4;
    }
  }
Done:
  gBS->RestoreTPL (Old);
  return Status;
}

STATIC BOOLEAN
DecodeName (UINT8 *Input, CHAR16 *Name)
{
  UINTN Dot = 0, Len = 0;
  for (UINTN I = 0; I < 12; I++) {
    UINT8 C = Input[I];
    if (C == 0) {
      continue;
    }
    if (I != Len) {
      return FALSE;
    }
    if (C == '.') {
      if (I < 1 || I > 8 || Dot != 0) {
        return FALSE;
      }
      Dot = I;
    } else if (!((C >= 'A' && C <= 'Z') || (C >= '0' && C <= '9') || C == '_' || C == '-')) {
      return FALSE;
    }
    Name[Len++] = C;
  }
  Name[Len] = 0;
  return Dot && Len > Dot + 1 && Len <= Dot + 4 &&
         StrCmp (Name + Dot, L".BAK") != 0 && StrCmp (Name, STAGE) != 0;
}

STATIC EFI_STATUS
CheckFile (EFI_FILE_PROTOCOL *Dir, CHAR16 *Name, UINT32 Size, UINT32 Expected)
{
  EFI_FILE_PROTOCOL *File;
  UINT32 Crc;
  UINTN N = Size + 1;
  EFI_STATUS Status = Dir->Open (Dir, &File, Name, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  UINT8 *Data = AllocatePool (N);
  if (Data == NULL) {
    File->Close (File);
    return EFI_OUT_OF_RESOURCES;
  }
  Status = File->Read (File, &N, Data);
  File->Close (File);
  if (!EFI_ERROR (Status)) {
    Crc = 0;
    if (N > 0) {
      Status = gBS->CalculateCrc32 (Data, N, &Crc);
    }
    if (!EFI_ERROR (Status) && (N != Size || Crc != Expected)) {
      Status = EFI_CRC_ERROR;
    }
  }
  FreePool (Data);
  return Status;
}

STATIC EFI_STATUS
Absent (EFI_FILE_PROTOCOL *Dir, CHAR16 *Name)
{
  EFI_FILE_PROTOCOL *File;
  EFI_STATUS Status = Dir->Open (Dir, &File, Name, EFI_FILE_MODE_READ, 0);
  if (Status == EFI_NOT_FOUND) {
    return EFI_SUCCESS;
  }
  if (!EFI_ERROR (Status)) {
    File->Close (File);
    return EFI_ALREADY_STARTED;
  }
  return Status;
}

STATIC EFI_STATUS
Rename (EFI_FILE_PROTOCOL *Dir, CHAR16 *From, CHAR16 *To)
{
  EFI_FILE_PROTOCOL *File;
  UINT64 Buf[80];
  EFI_FILE_INFO *Info = (VOID *)Buf;
  UINTN Size = sizeof Buf;
  EFI_STATUS Status = Absent (Dir, To);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = Dir->Open (Dir, &File, From, RW, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &Size, Info);
  if (!EFI_ERROR (Status)) {
    Info->Size = SIZE_OF_EFI_FILE_INFO + StrSize (To);
    CopyMem (Info->FileName, To, StrSize (To));
    Status = File->SetInfo (File, &gEfiFileInfoGuid, Info->Size, Info);
  }
  File->Close (File);
  return Status;
}

STATIC EFI_STATUS
Install (EFI_FILE_PROTOCOL *Dir, CHAR16 *Name, UINT8 *Data, UINT32 Size,
         UINT32 PreviousSize, UINT32 PreviousCrc)
{
  EFI_FILE_PROTOCOL *File;
  EFI_STATUS Status;
  CHAR16 Backup[13];
  BOOLEAN Replace = PreviousSize != MAX_UINT32;
  UINTN N = Size;
  UINT32 Crc;
  Status = gBS->CalculateCrc32 (Data, Size, &Crc);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Replace) {
    Status = CheckFile (Dir, Name, PreviousSize, PreviousCrc);
    if (EFI_ERROR (Status)) {
      Print (L"Existing file does not match the sender's original.\r\n");
      return Status;
    }
    for (UINTN I = 0; I < 1000; I++) {
      UnicodeSPrint (Backup, sizeof Backup, L"HS%06u.BAK", (UINT32)I);
      Status = Absent (Dir, Backup);
      if (Status != EFI_ALREADY_STARTED) {
        break;
      }
    }
  } else {
    Status = Absent (Dir, Name);
  }
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = Absent (Dir, STAGE);
  if (EFI_ERROR (Status)) {
    Print (L"Check existing " STAGE L" before retrying.\r\n");
    return Status;
  }
  Status = Dir->Open (Dir, &File, STAGE, RW | EFI_FILE_MODE_CREATE, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = File->Write (File, &N, Data);
  if (!EFI_ERROR (Status) && N != Size) {
    Status = EFI_VOLUME_FULL;
  }
  if (!EFI_ERROR (Status)) {
    Status = File->Flush (File);
  }
  if (EFI_ERROR (Status)) {
    File->Delete (File);
    return Status;
  }
  File->Close (File);
  Status = CheckFile (Dir, STAGE, Size, Crc);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Replace) {
    Status = Rename (Dir, Name, Backup);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Print (L"HS1 BACKUP %s\r\n", Backup);
  }
  Status = Rename (Dir, STAGE, Name);
  if (!EFI_ERROR (Status)) {
    Status = CheckFile (Dir, Name, Size, Crc);
    if (EFI_ERROR (Status)) {
      Rename (Dir, Name, STAGE);
    }
  }
  if (EFI_ERROR (Status) && Replace) {
    EFI_STATUS Restore = Rename (Dir, Backup, Name);
    Print (L"Restore %s from %s: %r\r\n", Name, Backup, Restore);
  }
  if (!EFI_ERROR (Status)) {
    Print (L"Verified %s  %u bytes  CRC32 %08x\r\n", Name, Size, Crc);
  }
  return Status;
}

STATIC EFI_STATUS
Receive (EFI_FILE_PROTOCOL *Dir)
{
  UINT8 Hdr[HEADER];
  CHAR16 Name[13];
  UINT32 Size, OldSize, Crc;
  EFI_STATUS Status = Frame (0, Hdr, HEADER);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Size = ReadUnaligned32 ((UINT32 *)(Hdr + 12));
  OldSize = ReadUnaligned32 ((UINT32 *)(Hdr + 16));
  if (!DecodeName (Hdr, Name) || Size == 0 || Size > MAX_BYTES ||
      (OldSize != MAX_UINT32 && OldSize > MAX_BYTES)) {
    return EFI_INVALID_PARAMETER;
  }
  UINT8 *Packet = AllocatePool (HEADER + Size + 4);
  if (Packet == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  UINT8 *Data = Packet + HEADER;
  CopyMem (Packet, Hdr, HEADER);
  for (UINT32 Pos = HEADER; Pos < HEADER + Size + 4; Pos += CHUNK) {
    Status = Frame (Pos, Packet + Pos, MIN (CHUNK, HEADER + Size + 4 - Pos));
    if (EFI_ERROR (Status)) {
      goto Done;
    }
  }
  Status = gBS->CalculateCrc32 (Packet, HEADER + Size, &Crc);
  if (EFI_ERROR (Status) || ReadUnaligned32 ((UINT32 *)(Data + Size)) != Crc) {
    Status = EFI_CRC_ERROR;
    goto Done;
  }
  if (StrCmp (Name, BOOT_FILE) == 0) {
    if (Size < 128 || Data[0] != 'M' || Data[1] != 'Z') {
      Status = EFI_LOAD_ERROR;
      goto Done;
    }
    UINT32 Pe = ReadUnaligned32 ((UINT32 *)(Data + 60));
    if (Pe > Size - 94 || ReadUnaligned32 ((UINT32 *)(Data + Pe)) != 0x4550 ||
        ReadUnaligned16 ((UINT16 *)(Data + Pe + 4)) != 0xaa64 ||
        ReadUnaligned16 ((UINT16 *)(Data + Pe + 24)) != 0x20b ||
        ReadUnaligned16 ((UINT16 *)(Data + Pe + 92)) != 10) {
      Status = EFI_LOAD_ERROR;
      goto Done;
    }
  }
  Status = Install (Dir, Name, Data, Size, OldSize, ReadUnaligned32 ((UINT32 *)(Hdr + 20)));
Done:
  FreePool (Packet);
  return Status;
}

STATIC CHAR16
WaitKey (VOID)
{
  EFI_INPUT_KEY Key;
  UINTN Index;
  for (;;) {
    if (EFI_ERROR (gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Index))) {
      return 0;
    }
    if (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      return Key.UnicodeChar;
    }
  }
}

VOID
HsUsbUpdate (VOID)
{
  EFI_FILE_PROTOCOL *Dir;
  gST->ConOut->ClearScreen (gST->ConOut);
  Print (L"USB File Update (SuzyQ)\r\n\r\nUSB: \\EFI\\BOOT\\   |   AP UART 115200 8N1\r\n");
  EFI_STATUS Status = FindBootDir (&Dir);
  if (!EFI_ERROR (Status)) {
    Print (L"Run the sender now. Press Q to cancel.\r\nHS1 READY\r\n");
    CHAR16 Key = WaitKey ();
    if (Key == 'q' || Key == 'Q' || Key == 0) {
      Dir->Close (Dir);
      return;
    }
    Status = Key == 'U' ? Receive (Dir) : EFI_ABORTED;
    Dir->Close (Dir);
  }
  if (EFI_ERROR (Status)) {
    Print (L"\r\nHS1 ERROR %r\r\n", Status);
  } else {
    Print (L"\r\nHS1 DONE\r\n");
  }
  Print (L"Press Enter to return to the UEFI menu.\r\n");
  while (WaitKey () != CHAR_CARRIAGE_RETURN) {
  }
}

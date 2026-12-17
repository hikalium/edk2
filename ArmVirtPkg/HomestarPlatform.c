// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Uefi.h>
#include <IndustryStandard/SmBios.h>
#include <Protocol/Smbios.h>
#include <Protocol/Cpu.h>
#include <Protocol/FdtClient.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>

STATIC VOID
AddRecord (EFI_SMBIOS_PROTOCOL *Smbios, UINT8 Type, VOID *Data, UINT8 Length,
           CONST CHAR8 *One, CONST CHAR8 *Two, CONST CHAR8 *Three)
{
  UINT8 Buffer[512];
  EFI_SMBIOS_TABLE_HEADER *Hdr = (VOID *)Buffer;
  EFI_SMBIOS_HANDLE Handle = SMBIOS_HANDLE_PI_RESERVED;
  CONST CHAR8 *Fields[] = { One, Two, Three };
  UINTN Pos = Length;
  EFI_STATUS Status;
  ZeroMem (Buffer, sizeof Buffer);
  CopyMem (Buffer, Data, Length);
  Hdr->Length = Length;
  Hdr->Type = Type;
  for (UINTN I = 0; I < ARRAY_SIZE (Fields) && Fields[I] != NULL; ++I) {
    UINTN Bytes = AsciiStrSize (Fields[I]);
    if (Pos + Bytes >= sizeof Buffer) {
      return;
    }
    CopyMem (&Buffer[Pos], Fields[I], Bytes);
    Pos += Bytes;
  }
  Status = Smbios->Add (Smbios, NULL, &Handle, Hdr);
  DEBUG ((DEBUG_INFO, "Homestar SMBIOS type %u: %r\n", Type, Status));
}

STATIC VOID
BoardInfo (EFI_SMBIOS_PROTOCOL *Smbios, UINT32 RamMiB)
{
  SMBIOS_TABLE_TYPE0 Bios = {0};
  SMBIOS_TABLE_TYPE1 System = {0};
  SMBIOS_TABLE_TYPE4 Cpu = {0};
  SMBIOS_TABLE_TYPE17 Memory = {0};
  CHAR8 Version[96];
  UnicodeStrToAsciiStrS ((CHAR16 *)PcdGetPtr (PcdFirmwareVersionString), Version, sizeof Version);
  Bios.Vendor = 1;
  Bios.BiosVersion = 2;
  Bios.BiosReleaseDate = 3;
  Bios.BiosSize = 127; // 8 MiB SPI
  Bios.BIOSCharacteristicsExtensionBytes[1] = BIT3;
  AddRecord (Smbios, 0, &Bios, sizeof Bios, "EDK II", Version, "11/16/2026");
  System.Manufacturer = 1;
  System.ProductName = 2;
  AddRecord (Smbios, 1, &System, sizeof System, "Lenovo", "Duet 5 Chromebook (Homestar)", NULL);
  Cpu.Socket = 1;
  Cpu.ProcessorType = 3;
  Cpu.ProcessorFamily = 0xfe;
  Cpu.ProcessorFamily2 = 0x101; // ARMv8
  Cpu.ProcessorManufacturer = 2;
  Cpu.ProcessorVersion = 3;
  Cpu.Status = 0x41;
  Cpu.CoreCount = Cpu.EnabledCoreCount = Cpu.ThreadCount = 8;
  Cpu.L1CacheHandle = Cpu.L2CacheHandle = Cpu.L3CacheHandle = 0xffff;
  AddRecord (Smbios, 4, &Cpu, sizeof Cpu, "SoC", "Qualcomm", "Qualcomm Snapdragon 7c Gen 2 (SC7180)");
  if (RamMiB >= 1024 && RamMiB < 32767) {
    Memory.Size = (UINT16)RamMiB;
    Memory.DeviceLocator = 1;
    Memory.MemoryErrorInformationHandle = 0xfffe;
    Memory.FormFactor = 0x0b;
    Memory.MemoryType = 0x1e;
    AddRecord (Smbios, 17, &Memory, sizeof Memory, "Onboard", NULL, NULL);
  }
}

EFI_STATUS EFIAPI
HomestarPlatformEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_CPU_ARCH_PROTOCOL *Cpu;
  EFI_SMBIOS_PROTOCOL *Smbios;
  FDT_CLIENT_PROTOCOL *Fdt;
  INT32 Node;
  UINTN Base = 0x0a600000;
  EFI_STATUS Status;
  BOOLEAN Virt;

  if (EFI_ERROR (gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&Cpu)) ||
      EFI_ERROR (gBS->LocateProtocol (&gEfiSmbiosProtocolGuid, NULL, (VOID **)&Smbios)) ||
      EFI_ERROR (gBS->LocateProtocol (&gFdtClientProtocolGuid, NULL, (VOID **)&Fdt))) {
    return EFI_NOT_FOUND;
  }
  Virt = !EFI_ERROR (Fdt->FindCompatibleNode (Fdt, "arm,pl011", &Node));
  BoardInfo (Smbios, Virt ? 2048 : MmioRead32 (0xb87ff004));
  if (Virt) {
    // QEMU virt, highmem=off, qemu-xhci at 00:01.0. No PCI bus on Homestar.
    UINTN Config = 0x3f008000;
    Status = Cpu->SetMemoryAttributes (Cpu, Config, SIZE_4KB, EFI_MEMORY_UC | EFI_MEMORY_XP);
    if (EFI_ERROR (Status) || (MmioRead32 (Config + 8) >> 8) != 0x0c0330) {
      return EFI_SUCCESS;
    }
    Base = 0x10000000;
    MmioWrite32 (Config + 0x10, Base);
    MmioWrite32 (Config + 0x14, 0);
    MmioWrite16 (Config + 4, 6);
  }
  // coreboot has already brought up the SC7180 PHY and selected DWC3 host mode.
  Status = Cpu->SetMemoryAttributes (Cpu, Base, SIZE_64KB, EFI_MEMORY_UC | EFI_MEMORY_XP);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  UINT32 Cap = MmioRead32 (Base);
  DEBUG ((DEBUG_INFO, "Homestar xHCI at %lx CAP=%08x\n", (UINT64)Base, Cap));
  if ((Cap & 0xff) < 0x20 || (Cap >> 16) < 0x90 || (Cap >> 16) >= 0x200) {
    return EFI_UNSUPPORTED;
  }
  return RegisterNonDiscoverableMmioDevice (
           NonDiscoverableDeviceTypeXhci, NonDiscoverableDeviceDmaTypeNonCoherent,
           NULL, NULL, 1, Base, (UINTN)SIZE_64KB);
}

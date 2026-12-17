// SPDX-License-Identifier: BSD-2-Clause-Patent
// Only the text driver sees this private BLT surface. EFI applications
// continue to see the native 1920x1080 framebuffer and GOP stride.
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL *mNative;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL mText;
STATIC EFI_GRAPHICS_OUTPUT_BLT_PIXEL mRow[1920];

STATIC EFI_STATUS EFIAPI
HomestarTextBlt (EFI_GRAPHICS_OUTPUT_PROTOCOL *This, EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Buffer,
                 EFI_GRAPHICS_OUTPUT_BLT_OPERATION Op, UINTN Sx, UINTN Sy,
                 UINTN Dx, UINTN Dy, UINTN Width, UINTN Height, UINTN Delta)
{
  EFI_STATUS Status;
  if (!Width || Width > 960 || !Height || Height > 540) {
    return EFI_INVALID_PARAMETER;
  }
  if (Op == EfiBltVideoFill || Op == EfiBltVideoToVideo) {
    return mNative->Blt (mNative, Buffer, Op, Sx*2, Sy*2, Dx*2, Dy*2, Width*2, Height*2, 0);
  }
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (Delta == 0) {
    Delta = Width * sizeof (*Buffer);
  }
  for (UINTN Y = 0; Y < Height; ++Y) {
    if (Op == EfiBltBufferToVideo) {
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL *In = (VOID *)((UINT8 *)Buffer + (Sy+Y)*Delta);
      for (UINTN X = 0; X < Width; ++X) {
        mRow[2*X] = mRow[2*X+1] = In[Sx+X];
      }
      for (UINTN I = 0; I < 2; ++I) {
        Status = mNative->Blt (mNative, mRow, Op, 0, 0, 2*Dx, 2*(Dy+Y)+I, 2*Width, 1, 0);
        if (EFI_ERROR (Status)) {
          return Status;
        }
      }
    } else if (Op == EfiBltVideoToBltBuffer) {
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Out = (VOID *)((UINT8 *)Buffer + (Dy+Y)*Delta);
      Status = mNative->Blt (mNative, mRow, Op, 2*Sx, 2*(Sy+Y), 0, 0, Width*2, 1, 0);
      if (EFI_ERROR (Status)) {
        return Status;
      }
      for (UINTN X = 0; X < Width; ++X) {
        Out[Dx+X] = mRow[2*X];
      }
    } else {
      return EFI_INVALID_PARAMETER;
    }
  }
  return EFI_SUCCESS;
}

STATIC VOID
HomestarScaleText (EFI_GRAPHICS_OUTPUT_PROTOCOL **Gop)
{
  mNative = *Gop;
  mText = **Gop;
  mText.Blt = HomestarTextBlt;
  *Gop = &mText;
}

/*******************************************************************************
  Metrology Binary file Assembler

  Summary:
    Include Library for Microchip Metrology
    
  Description:
    - Join Metrology Lib binary file together Metrology driver
*******************************************************************************/

/*****************************************************************************
 Copyright (C) 2022 Microchip Technology Inc. and its subsidiaries.

Microchip Technology Inc. and its subsidiaries.

Subject to your compliance with these terms, you may use Microchip software 
and any derivatives exclusively with Microchip products. It is your 
responsibility to comply with third party license terms applicable to your 
use of third party software (including open source software) that may 
accompany Microchip software.

THIS SOFTWARE IS SUPPLIED BY MICROCHIP "AS IS". NO WARRANTIES, WHETHER 
EXPRESS, IMPLIED OR STATUTORY, APPLY TO THIS SOFTWARE, INCLUDING ANY IMPLIED 
WARRANTIES OF NON-INFRINGEMENT, MERCHANTABILITY, AND FITNESS FOR A PARTICULAR 
PURPOSE.

IN NO EVENT WILL MICROCHIP BE LIABLE FOR ANY INDIRECT, SPECIAL, PUNITIVE, 
INCIDENTAL OR CONSEQUENTIAL LOSS, DAMAGE, COST OR EXPENSE OF ANY KIND 
WHATSOEVER RELATED TO THE SOFTWARE, HOWEVER CAUSED, EVEN IF MICROCHIP HAS 
BEEN ADVISED OF THE POSSIBILITY OR THE DAMAGES ARE FORESEEABLE. TO THE 
FULLEST EXTENT ALLOWED BY LAW, MICROCHIP'S TOTAL LIABILITY ON ALL CLAIMS IN 
ANY WAY RELATED TO THIS SOFTWARE WILL NOT EXCEED THE AMOUNT OF FEES, IF ANY, 
THAT YOU HAVE PAID DIRECTLY TO MICROCHIP FOR THIS SOFTWARE.
*****************************************************************************/

  .section .core1_metrology, "a"
  .global core1_image_header
  .global met_bin_start
  .global met_bin_end

  .align 8
core1_image_header:
  .word 0x4D455431    /* Magic "MET1" */
  .word 0x00010000    /* Version 1.0.0 */
  .word (met_bin_end - met_bin_start)  /* Binary Size */
  .word 0x00000000    /* CRC32 reserved */
  .word 0, 0, 0, 0    /* Reserved slots */

  /* No alignment here: drv_metrology.c expects the payload at header + 0x20 */
met_bin_start:
  .if (met_bin_start - core1_image_header) - 0x20
  .error "Core1 payload must start at core1_image_header + 0x20"
  .endif
  .incbin "./core1_metlib.bin"
  .align 8
met_bin_end:

#ifndef FTX1_FT8_STACK_PROBE_H
#define FTX1_FT8_STACK_PROBE_H

#define FTX1_STACK_PROBE_BOTTOM 0x606d0000
#define FTX1_OLD_FT8_STACK_TOP 0x606d9000
/* NORTi can retain a suspended SYS context near the boot stack top.
   Leave the upper 8 KiB untouched, including space below that context. */
#define FTX1_STACK_PROBE_END 0x606da000
#define FTX1_STOCK_IRQ_STACK_TOP 0x606dbfc0
#define FTX1_STOCK_SVC_STACK_TOP 0x606dc000
#define FTX1_STACK_PROBE_PATTERN 0xa53c97e1

#endif

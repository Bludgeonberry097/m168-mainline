// Заголовок arm64 Image. U-Boot запускает это как ядро; свой FDT он
// передаёт в x0, мы его выбрасываем и отдаём mainline-ядру наш DTB.
	.text
	.globl _start
_start:
	b	entry
	.long	0
	.quad	0x80000		// text_offset
	.quad	IMAGE_SIZE
	.quad	0xa		// LE, 4K, в любом месте
	.quad	0, 0, 0
	.ascii	"ARM\x64"
	.long	0
entry:
	adr	x0, dtb
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	adr	x4, _start
	add	x4, x4, #0x180, lsl #12	// 0x80080000 + 0x180000 = 0x80200000
	br	x4
	.balign	8
dtb:
	.incbin	"a032f.dtb"
	.org	0x180000	// сразу за этим лежит Image

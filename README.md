# demacOprx - OS Simulation for CO2018

Operating System Simulation with DMA (Verilator RTL) for HCMC University of Technology Course CO2018.

## Build full OS simulation - The output file ./os

```bash
make os    # Build full OS simulation. The output file ./os
```
Run os simulation
```bash
# OS simulation
./os [configuration_file]
```

## Build only DMA module - The output file dma_testbench

```bash
make dma 
```
Run DMA module:
```bash
./dma_testbench
./dma_testbench 0x1000 0x2000 1024
```
## demacOprx environment
Ubuntu Virtual Machine image for Intel-x86 and AARCH64 (required HCMUT.SSO system)
[Course CO2018 Documentation](https://docs.google.com/document/d/1vCxl0sBotFjONqRJBAlnkTVYtlL1XZQrTyVl_dO0zxg/edit?usp=sharing "Course CO2018 Documentation - HCMC University of Technology")

## License

See [LICENSE](LICENSE) — educational use only for CO2018.
## Paging 32-bit cơ bản

Project hiện chọn nhánh 32-bit trong `include/os-cfg.h` (`MM64` tắt).
Phần được giữ và đã kiểm tra: khởi tạo RAM/context, alloc/free region, tăng sbrk,
cấp frame, bảng trang một cấp 256 byte, read/write, syscall memmap INC/IO theo PID
và kết quả READ vào thanh ghi CPU.

Paging 32-bit hỗ trợ swap out và nạp lại khi READ/WRITE. Khi RAM đầy, nó dùng
FIFO của tiến trình và cần một slot swap trống. ALLOC khi hết frame, `kmalloc`
và copy user/kernel vẫn đang làm.

Bản gộp dùng scheduler MLQ và worker DMA từ nhánh `D`. Sau `make os`, chạy
`./os os_dma_test` hoặc `./os os_dma_real`. DMA nhận vùng user đang ở RAM với
dải frame vật lý liên tục, địa chỉ và độ dài chia hết cho 4. READ/WRITE, FREE
hoặc swap đụng buffer đang dùng sẽ trả lỗi trong khi request đang chờ hay chạy.

Kiểm tra module trên source chính: PASS basic 32-bit paging (16669 checks).
Số assertion bao gồm kiểm tra từng entry của bảng trang, không phải số kịch bản.
Đã kiểm tra page/frame 0, ranh giới trang, byte 255, free/reuse, giới hạn vùng,
quyền theo PID, hết RAM/rollback và CPU READ ở mốc paging cơ bản.
Log kiểm tra local nằm trong `obj/paging-basic-check/` (được Git bỏ qua).

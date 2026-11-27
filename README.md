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

## Paging 32-bit và vùng nhớ kernel

Nhánh mặc định dùng bảng trang một cấp, địa chỉ ảo 22 bit và trang 256 byte. Mỗi PID có bảng trang user riêng. Nửa dưới của không gian địa chỉ (2 MiB) dành cho user, nửa trên dành cho kernel và dùng chung một bảng trang. PTE có 13 bit số frame nên bản 32-bit sử dụng tối đa 2 MiB RAM. Khi input khai báo nhiều hơn, chương trình thông báo dung lượng thực dùng.

### Bố trí vùng user theo kích thước

| VMA | Kích thước yêu cầu | Khoảng địa chỉ ảo |
| --- | --- | --- |
| Small (0) | 1–256 byte | `[0x000000, 0x040000)` |
| Medium (1) | 257–4096 byte | `[0x040000, 0x0C0000)` |
| Large (2) | Trên 4096 byte | `[0x0C0000, 0x200000)` |

`alloc size reg` chọn VMA theo kích thước, lưu địa chỉ đầu vào thanh ghi và lưu VMA của vùng trong bảng `symrgtbl`. Mỗi VMA có `sbrk`, giới hạn địa chỉ và danh sách vùng đã `free` riêng. `sbrk` tăng theo byte và bảng trang mở rộng theo trang. Một yêu cầu vượt giới hạn VMA đã chọn sẽ báo lỗi. Mỗi lần cấp phát tối đa 1,25 MiB theo dung lượng vùng Large, đồng thời chịu giới hạn RAM và swap.

- `kmalloc size reg` cấp các frame RAM liên tiếp. Kernel quản lý ánh xạ, mỗi PID giữ riêng các ID vùng được cấp. `read/write` chỉ truy cập vùng user. `copy_from_user` và `copy_to_user` lấy từ đầu vùng nguồn và áp dụng offset vào vùng đích.
- Thư viện gửi PID và tham số qua syscall `memmap` số 17. `MAP_OP` nhận địa chỉ user căn trang và số trang, yêu cầu cả dải nằm trong một VMA, cấp các trang mới có nội dung bằng 0 và bảo toàn những trang đã ánh xạ. Quyền đọc/ghi phụ thuộc vào vùng đã cấp cho PID.
- Khi hết frame, FIFO toàn hệ thống chọn trang user vào RAM sớm nhất trong số các trang DMA đang không dùng. Các bank swap có dung lượng khác 0 được dùng theo thứ tự cấu hình. Khi RAM đầy, swap-in đổi nội dung frame nạn nhân với chính slot của trang cần đọc. Một vùng user có thể lớn hơn RAM nếu RAM và swap còn đủ chỗ.
- DMA chạy trên worker riêng. Lệnh phụ thuộc vào buffer bận nhường CPU và được thử lại. Lỗi vĩnh viễn được in kèm PID và chỉ số lệnh (đếm từ 0). Khi PID kết thúc, hệ thống trả frame user, slot swap và vùng kernel sau khi DMA dùng xong.

### Kiểm tra

```sh
make check-paging
make os
./os os_dma_real
./os os_1_mlq_paging_small_1K
```

`check-paging` kiểm tra thư viện bộ nhớ và syscall với trạng thái DMA được điều khiển để kiểm tra FIFO và thu hồi frame. `os_dma_real` chạy DMA Verilator thật. Một số input mẫu dùng vùng chưa cấp hoặc offset ngoài vùng, chẳng hạn lệnh cuối của `input/proc/m0s`. Những lệnh này sẽ báo lỗi.

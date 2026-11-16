# Thay đổi source — Paging 32-bit và tách user/kernel

## 1. Phạm vi đã sửa lại

Phần bạn phụ trách là `libmem.c`, `mm-vm.c`, `mm.c`, `mm-memphy.c` và syscall
bộ nhớ. **Không triển khai cây phân trang 64-bit trong `mm64.c`.**

Các thay đổi trước đây của mình trong `src/mm64.c` đã được hoàn tác. File hiện
khớp từng byte với bản gốc ở `paging-basic/original/mm64.c`. Đây là thao tác gỡ
phần đã sửa nhầm phạm vi; các lần phát triển tiếp theo không sửa file đó.

Mốc hiện tại đã kiểm tra được `alloc/free/read/write`, tăng `sbrk`, mở rộng VMA,
kiểm tra vùng user và syscall tra PID trên nhánh paging 32-bit. Chưa hoàn thành
toàn bộ nhiệm vụ có swap, replacement, kmalloc và copy user/kernel.

## 2. Cấu hình 32-bit thực tế của khung

| Thuộc tính | Giá trị |
| --- | --- |
| Kiểu `addr_t` khi tắt MM64 | `uint32_t` |
| Bus địa chỉ mô phỏng | 22 bit, không gian 4 MiB |
| Page/frame size | 256 byte |
| Offset | 8 bit |
| Số trang | 16384 |
| Bảng trang | Một cấp, 16384 entry `uint32_t`, 64 KiB mỗi context |
| User space trong thiết kế này | `[0x00000000, 0x00200000)` |
| Kernel space dành riêng | `[0x00200000, 0x00400000)` |

32-bit ở đây chỉ kiểu lưu địa chỉ của nhánh bài; không có nghĩa bus mô phỏng
sử dụng đủ 32 bit. Việc chia hai nửa user/kernel là lựa chọn triển khai hiện tại,
không phải yêu cầu mọi OS thực tế phải dùng tỷ lệ này.

Kernel có memory context riêng qua `krnl_t`; user không được cấp phát hoặc
đọc/ghi vượt giới hạn user. Việc cấp vùng kernel bằng kmalloc và copy dữ liệu
qua hai không gian vẫn là mốc tiếp theo.

## 3. Source đang dùng và danh sách thay đổi

Code chính là **`src/`**. Không sửa tiếp trong `paging-basic/review-src/`:
đó là bản MM64 cũ, chỉ giữ để tra lịch sử.

| File | Thay đổi hiện tại |
| --- | --- |
| [src/mm.c](src/mm.c) | Khôi phục chức năng nhánh paging 32-bit từ các stub: khởi tạo, PTE một cấp, cấp frame, mapping và helper |
| [src/libmem.c](src/libmem.c) | Alloc/free/read/write, giới hạn user, chọn page size theo cấu hình, truyền lỗi, trả byte đúng |
| [src/mm-vm.c](src/mm-vm.c) | Tìm VMA an toàn, khoảng dự kiến, kiểm tra overlap, tăng giới hạn và rollback frame |
| [src/mm-memphy.c](src/mm-memphy.c) | Quản lý frame trống, khởi tạo danh sách, đọc/ghi có kiểm tra giới hạn |
| [src/sys_mem.c](src/sys_mem.c) | Include đúng cấu hình, tra PID trong kernel, kiểm tra quyền và xử lý syscall bộ nhớ |
| [include/mm.h](include/mm.h) | Bổ sung include guard, `MM_PAGE_SIZE` và `MM_USER_LIMIT` cho code thư viện dùng chung |
| [src/cpu.c](src/cpu.c) | Giữ sửa READ đã được duyệt: nhận byte qua biến tạm rồi lưu vào thanh ghi đích |

`src/mm64.c` đã về bản gốc. `os-cfg.h`, `os.c`, scheduler, queue, Makefile,
input và output mẫu không được sửa trong lần chuyển về 32-bit.

## 4. Chi tiết `src/mm.c`

File này trước đó có nhiều hàm chỉ in deprecated rồi trả thành công. Nhánh
`#if !defined(MM64)` hiện có các phần sau:

- `init_mm`: cấp bảng trang một cấp bằng calloc, tạo VMA 0 rỗng, khởi tạo symbol
  table, free list, FIFO và cache pool. Caller user bắt đầu tại 0; context kernel
  được khởi tạo với `caller == NULL` bắt đầu tại `MM_USER_LIMIT`.
- `init_pte`: khởi tạo PTE resident hoặc swapped, xử lý dirty bit và chấp nhận
  frame 0. Cập nhật metadata swapped chưa đồng nghĩa đã có luồng swap hoàn chỉnh.
- `pte_get_entry`: lấy giá trị `mm->pgd[pgn]`, kiểm tra giới hạn trang.
- `pte_set_entry`: ghi giá trị PTE 32-bit, từ chối giá trị vượt `UINT32_MAX`.
- `pte_set_fpn`: tạo mapping resident trong đúng memory context.
- `pte_set_swap`: cập nhật PTE chứa loại và offset SWAP của caller.
- `get_pd_from_address/get_pd_from_pagenum`: giữ chữ ký chung nhưng nhánh 32-bit
  chỉ dùng page index một cấp; không tạo cây PGD/P4D/PUD/PMD/PT.
- `alloc_pages_range`: lấy frame và tạo danh sách tạm; thiếu frame thì trả các
  frame đã lấy. Giữ kiểu trạng thái có sẵn: 0 thành công, `(addr_t)-3000` khi lỗi.
- `vmap_page_range`: kiểm tra toàn bộ yêu cầu rồi map các trang user chưa có PTE;
  nếu lỗi thì xóa các mapping mới. Frame user không cần liên tục về vật lý.
- `vm_map_ram`: phối hợp lấy frame/map trang, truyền lỗi và xử lý danh sách tạm.
- `vmap_pgd_memset`: kiểm tra một khoảng PTE trống; không xóa âm thầm mapping sống.
- `__swap_cp_page`: helper chép nội dung một frame giữa hai thiết bị, có kiểm tra
  phạm vi. Chưa có chính sách chọn victim và điều phối swap-in/out hoàn chỉnh.
- Helper tạo region, thêm region/page vào danh sách và in trạng thái đã có thân
  hàm. `print_pgtbl` hiển thị các entry khác 0 của bảng trang một cấp.

Các hàm PTE theo đúng prototype chung trong `mm.h`; không sửa API của mm64.c.

## 5. Chi tiết `src/libmem.c`

### Alloc và sbrk

- `get_symrg_byid` kiểm tra context và chặn `rgid >= PAGING_MAX_SYMTBL_SZ`.
- `__alloc` kiểm tra size, region ID, context và region đang dùng.
- Giữ nhánh tái sử dụng free region.
- Nếu không có vùng phù hợp, cấp từ `sbrk`; chỉ gọi syscall INC khi cần vượt
  `vm_end`. Tính địa chỉ và giới hạn bằng macro theo cấu hình hiện tại.
- Chỉ tăng `sbrk` và ghi symbol table sau khi mở rộng thành công.
- Một yêu cầu giới hạn ở `INT32_MAX` byte do helper free-region có `int size`;
  giới hạn user 2 MiB của nhánh này sẽ chặn sớm hơn nếu cần.

| Thao tác | Region mới | sbrk | vm_end |
| --- | --- | ---: | ---: |
| Khởi tạo user | Chưa có | 0 | 0 |
| `alloc 5000 1` | `[0,5000)` | 5000 | 5120 |
| `alloc 100 2` | `[5000,5100)` | 5100 | 5120 |

### Free

- `__free` kiểm tra ID, từ chối double-free, tạo node free region và xóa symbol.
- Vùng được đưa vào free list để lần alloc sau tái sử dụng.
- Giữ nguyên trang RAM đang map vì một trang có thể còn region khác.
- `enlist_vm_freerg_list` luôn khởi tạo liên kết node, kể cả khi danh sách rỗng.
- Chưa bổ sung gộp mọi region liền kề hoặc thu hồi toàn bộ bộ nhớ khi process thoát.

### Read/write

- Dùng `MM_PAGE_SIZE`: nhánh 32-bit là 256, không còn ép đường chung dùng 4096.
- `pg_getpage` lấy PTE từ đúng context; trang không resident trả lỗi ở mốc basic.
- `pg_getval/pg_setval` tính FPN/offset, gọi syscall IO và truyền trạng thái lỗi.
  Ghi thành công còn đánh dấu dirty trong PTE.
- `__read/__write` kiểm tra region còn sống, VMA, offset và dùng memory context
  user của caller thay vì lấy nhầm `krnl->mm`.
- `libread` chỉ ghi kết quả khi đọc thành công; chuyển byte qua unsigned char
  để giữ giá trị 0..255.
- Giữ khóa `mmvm_lock` quanh các thao tác vùng nhớ đã triển khai.

Công thức ở chế độ 32-bit:

```text
virtual_address  = region_start + offset
page_number      = virtual_address / 256
page_offset      = virtual_address % 256
physical_address = frame_number * 256 + page_offset
```

## 6. Chi tiết `src/mm-vm.c`

- `get_vma_by_num`: duyệt có kiểm tra NULL và so đúng ID.
- `get_vm_area_node_at_brk`: tạo khoảng dự kiến, kiểm tra tràn và giới hạn user.
- `validate_overlap_vm_area`: kiểm tra khoảng mở rộng dự kiến với các VMA khác.
- `inc_vma_limit`: làm tròn số byte theo page size, lấy frame, map và rollback
  nếu thất bại; chỉ cập nhật `vm_end` sau thành công. Không tự tăng `sbrk`.
- Các phép tính chọn hình học bộ nhớ qua macro, không triển khai thuật toán MM64.

## 7. Chi tiết `src/mm-memphy.c`

- `MEMPHY_get_freefp`: trả FPN, cập nhật đầu free list rồi giải phóng node cũ.
- `MEMPHY_format`: khởi tạo các node bằng calloc; xử lý cả thiết bị chỉ một frame
  và hoàn tác danh sách tạm nếu allocation thất bại.
- `MEMPHY_put_freefp`: kiểm tra phạm vi, tránh trả trùng frame và kiểm tra malloc.
- Các hàm đọc/ghi kiểm tra con trỏ, storage, giới hạn địa chỉ.
- Sửa kiểm tra chế độ truy cập tuần tự cho phù hợp rdmflg.
- `init_memphy`: dùng page size của nhánh đang chọn, xử lý lỗi khởi tạo; giới hạn
  dung lượng ở INT32_MAX để tương thích trường maxsz kiểu int của khung.

## 8. Syscall và CPU

`sys_mem.c` include common.h trước os-mm.h để chọn đúng kiểu địa chỉ. Handler
memmap tìm PCB thật bằng PID qua `krnl->running_list`, lấy context phía kernel
và xử lý INC/IO. Không truyền PCB làm đối số syscall và không dùng PCB giả.

Trước IO, handler kiểm tra địa chỉ vật lý tương ứng với một byte thuộc region
user còn sống của PID đang gọi. PID không tồn tại, vùng ngoài user, vùng của PID
khác hoặc địa chỉ ngoài RAM bị từ chối.

`cpu.c` giữ sửa trước đó đã được duyệt: READ nhận qua biến tạm, kiểm tra số thanh
 ghi rồi lưu vào `proc->regs[đích]`. File không có sửa thêm trong lần chuyển 32-bit.

Scheduler phải duy trì running list hợp lệ. Đồng bộ danh sách này và lifetime
PCB khi chạy nhiều CPU vẫn cần phối hợp với người làm scheduler.

## 9. Chạy kiểm tra đúng nhánh 32-bit

```powershell
python paging-basic/run_tests.py
python paging-basic/refresh_review.py
```

Test dùng source thật trong src/, biên dịch **mm.c**, không biên dịch mm64.c.
`paging-basic/config32.h` đọc cấu hình chung rồi undef MM64 riêng cho các đơn vị
biên dịch của test. `include/os-cfg.h` của nhóm vẫn giữ nguyên cấu hình mặc định.

Kết quả lần chuyển phạm vi: **PASS basic 32-bit paging (16670 checks)**.
Số assertion bao gồm việc kiểm tra từng entry của bảng trang rỗng, không phải
16670 kịch bản độc lập.

Các trường hợp chính: kiểu địa chỉ 32-bit; bảng trang một cấp; frame 0; region
khác địa chỉ 0; ranh giới 255/256 và 4095/4096; byte 255; cách ly hai PID; ID/offset
sai; syscall trái quyền; giới hạn user/kernel; hết RAM và rollback; free, double-free,
tái sử dụng vùng; READ qua CPU ghi đúng thanh ghi.

Log mới: `paging-basic/build/source32-compile.log` và `source32-test.log`.
Các kết quả 615 assertion và log source/review-copy cũ thuộc giai đoạn MM64 đã bỏ,
không dùng chúng để kết luận phần 32-bit hiện tại.

Chưa kiểm tra full OS cùng scheduler và DMA. Nếu nhóm muốn build ./os ở chế độ
32-bit, toàn bộ C/C++ liên quan phải dùng cùng cấu hình; chỉ truyền -UMM64 trước
một header lại define MM64 là chưa đủ. Test đã xử lý thứ tự này bằng forced include.

## 10. Trạng thái toàn bộ nhiệm vụ bạn được giao

| Đầu việc | Trạng thái |
| --- | --- |
| Paging 32-bit, init, alloc/free/read/write, sbrk | Đã kiểm tra mốc basic |
| Memory context user riêng, kernel riêng và kiểm tra truy cập user | Đã có nền và kiểm tra |
| Memmap INC/IO, PID và krnl_t | Đã kiểm tra |
| Helper chép frame, PTE swapped | Đã có helper; chưa có luồng swap đầy đủ |
| Swap-in/out và page replacement FIFO | Chưa hoàn thiện |
| Kmalloc liên tục về vật lý | Chưa hoàn thiện |
| Copy_from_user/copy_to_user và helper truy cập kernel | Chưa hoàn thiện |
| Process cleanup, tích hợp nhiều CPU và full OS | Chưa hoàn thiện |
| MM64 nhiều cấp | Ngoài phần của bạn; mm64.c đã về bản gốc |

## 11. Vai trò thư mục paging-basic

- `test_paging.c`, `run_tests.py`, `config32.h`: bài kiểm tra 32-bit hiện tại.
- `refresh_review.py`, `change-audit.json`, `scope32-protected.json`: kiểm tra phạm
  vi sửa và chứng minh mm64.c/cấu hình chung không bị đổi thêm.
- `original/`: bản lưu trước thay đổi ban đầu, có mm64.c dùng để hoàn tác.
- `review-src/`, `required-fixes.patch`: bản MM64 cũ để tra lịch sử, không áp lại
  lên source hiện tại và không dùng làm bản làm việc.
- `history-mm64/`: README/hướng dẫn cũ trước khi sửa đúng phạm vi.
- `implement.py`, `migrate32.py`: script thao tác một lần; không chạy lại.
- `build/`: executable và log các lần kiểm tra; ưu tiên log có tên source32.

## 12. Ví dụ chương trình ở chế độ 32-bit

```text
20 7
alloc 5000 1
write 65 1 0
write 66 1 255
write 67 1 256
read 1 0 2
read 1 255 3
read 1 256 4
```

Cần có regs[2] = 65, regs[3] = 66, regs[4] = 67. Region dài 5000 byte được map
bằng 20 trang 256 byte; sbrk = 5000 và vm_end = 5120. Chạy qua ./os còn phụ thuộc
scheduler của nhóm; test module hiện tại đã thực thi bằng run() của CPU.
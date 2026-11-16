# Ghi chú thay đổi source — Paging cơ bản MM64

Tài liệu này tổng hợp các thay đổi đã thực hiện trong phiên làm việc để chạy luồng
`alloc → write → read`. Code đang dùng nằm trong **`src/`**.
`paging-basic/review-src/` là bản sao để đối chiếu, không phải nơi tiếp tục sửa code.

## 1. Phạm vi đã hoàn thành

- Giữ cấu hình MM64 đang có, dùng trang **4096 byte**.
- Khởi tạo memory context và VMA mặc định số `0`.
- Tạo bảng trang 5 cấp theo nhu cầu, bắt đầu từ PGD.
- Cấp frame và map ngay vào RAM khi cần mở rộng vùng nhớ.
- Cấp phát region, quản lý `sbrk` và `vm_end`.
- Đọc/ghi một byte qua dịch địa chỉ và syscall `memmap` số `17`.
- Kernel tìm tiến trình bằng PID, kiểm tra quyền truy cập vùng user của PID đó.
- Khi thiếu frame, trả lỗi và hoàn tác những frame vừa lấy trong yêu cầu đó.
- Sửa nhánh CPU READ để byte đọc được đi vào thanh ghi đích.

Đây là **mốc paging cơ bản dùng RAM**. Chưa hoàn thiện swap, page replacement,
kmalloc, copy user/kernel, DMA hoặc toàn bộ mô phỏng OS.

## 2. Danh sách source đã thay đổi

| File | Nội dung chính | Cách thay đổi |
| --- | --- | --- |
| [src/mm64.c](src/mm64.c) | Khởi tạo MM64, tra/ghi PTE, cấp frame và map trang | Thêm code tại TODO, giữ các dòng khung cũ |
| [src/mm-vm.c](src/mm-vm.c) | Tìm VMA, tạo khoảng dự kiến, kiểm tra overlap, mở rộng VMA | Điền TODO và sửa hàm tìm VMA đã được duyệt |
| [src/mm-memphy.c](src/mm-memphy.c) | Lấy frame trống đúng cách | Thêm code tại TODO |
| [src/libmem.c](src/libmem.c) | Cấp region, đọc/ghi, kiểu địa chỉ MM64 và truyền lỗi | Điền TODO và áp các sửa ngoài TODO đã được duyệt |
| [src/sys_mem.c](src/sys_mem.c) | Sửa include, tra PID và xử lý syscall bộ nhớ | Điền TODO và áp sửa include đã được duyệt |
| [src/cpu.c](src/cpu.c) | Nhận kết quả READ vào thanh ghi đích | Áp sửa ngoài TODO đã được duyệt |

Không thay đổi header, cấu hình `os-cfg.h`, `mm.c` 32-bit, `mem.c` cũ, scheduler,
queue, Makefile, input và output mẫu trong đợt triển khai này.

## 3. Chi tiết `src/mm64.c`

### `init_mm()`

Trước đây hàm còn thiếu khởi tạo PGD, liên kết VMA và các trường quản lý.
Một số con trỏ trong khung cũ chưa có giá trị hợp lệ.

Phần thêm mới:

- Kiểm tra `mm` và kết quả cấp phát VMA.
- Dùng một `struct mm_struct` khởi tạo bằng `0` để các con trỏ và symbol table rỗng.
- Cấp PGD bằng `calloc(512, sizeof(*pgd))`.
- Khởi tạo VMA số `0` với `vm_start = sbrk = vm_end = 0`.
- Gắn `vma0->vm_mm = mm`, `mm->mmap = vma0`.
- Free-region list, FIFO và cache pool ban đầu rỗng.
- Chấp nhận `caller == NULL`, phù hợp lời gọi khởi tạo `os.mm` trong `os.c`.
- Xử lý lỗi cấp phát và giải phóng phần vừa tạo nếu thất bại.

Chỉ bảng gốc được cấp ngay. Chưa cấp frame RAM cho dữ liệu user tại bước này.

### `get_pd_from_address()`

Giữ phần tách chỉ số PGD/P4D/PUD/PMD/PT có sẵn và thêm kiểm tra canonical address:
các bit cao phải khớp với bit dấu của địa chỉ 57-bit. Địa chỉ không hợp lệ trả `-1`.

### `pte_get_entry()`

- Bỏ allocation giả trước khi thực hiện phần logic mới.
- Kiểm tra memory context, PGD và page number.
- Đi qua PGD → P4D → PUD → PMD → PT.
- Nếu thiếu một nhánh thì trả entry `0`.
- Nếu tìm thấy thì trả **giá trị PTE**, thay cho việc để dòng cũ trả địa chỉ biến con trỏ cục bộ.

### `pte_set_entry()`

- Bỏ allocation giả trước khi thực hiện phần logic mới.
- Đi qua cây bảng trang, cấp bảng con 512 entry khi cần.
- Ghi giá trị vào entry ở bảng PT cuối cùng.
- Khi xóa một entry chưa tồn tại, không tạo thêm bảng con.
- Trả lỗi nếu không tạo được bảng cần thiết.

**Quy ước biểu diễn:** entry trung gian lưu con trỏ của chương trình mô phỏng tới
bảng con; entry cuối lưu PTE theo format của khung bài. Các con trỏ này không phải
địa chỉ vật lý trong RAM mô phỏng. Các trường `mm->p4d/pud/pmd/pt` không đại diện
cho toàn bộ nhánh cây và hiện để `NULL`; việc duyệt bắt đầu từ `mm->pgd`.

### `pte_set_fpn()`

- Kiểm tra FPN biểu diễn được bằng mask có sẵn.
- Tạo entry có `present = 1`, không đặt `swapped`, chứa FPN được truyền vào.
- Ghi entry bằng `pte_set_entry()` trên memory context được chỉ định.
- Frame số `0` được chấp nhận trong đường mapping mới.

### `pte_set_swap()`

- Kiểm tra loại SWAP và offset theo format PTE.
- Tạo entry có `swapped = 1`, `present = 0` và thông tin vị trí SWAP.
- Ghi vào bảng trang của caller.

Đây mới là cập nhật metadata PTE; chưa triển khai luồng chuyển dữ liệu swap-in/out.

### `alloc_pages_range()`

- Lấy số frame yêu cầu từ `caller->krnl->mram`.
- Tạo danh sách node chứa FPN và thông tin owner.
- Nếu thiếu frame hoặc không cấp được node, trả lại các frame đã lấy và xóa danh sách tạm.
- Giữ prototype trả về `addr_t` có sẵn: thành công trả `0`, lỗi trả `(addr_t)-3000`.
  Nơi gọi mới so sánh bằng `!= 0`, không dùng `< 0` với kiểu không dấu.

### `vmap_page_range()`

- Kiểm tra địa chỉ bắt đầu căn trang, số trang, danh sách frame và tràn địa chỉ.
- Kiểm tra các trang đích chưa có entry trước khi map.
- Map từng page number tới frame tương ứng; frame user không cần liên tục về vật lý.
- Nếu một bước map thất bại, xóa các mapping vừa tạo trong lần gọi đó.
- Ghi khoảng đã map vào `ret_rg`.

## 4. Chi tiết `src/mm-vm.c`

### `get_vma_by_num()`

Thay vòng lặp cũ có thể dereference `NULL` bằng cách duyệt từng node, so sánh đúng
`vm_id` và trả `NULL` nếu không tìm thấy. Có kiểm tra `mm == NULL` và ID âm.

### `get_vm_area_node_at_brk()`

- Khởi tạo con trỏ kết quả trước khi dùng.
- Kiểm tra caller, memory context, VMA và kích thước.
- Kiểm tra tràn khi cộng địa chỉ.
- Tạo region dự kiến `[sbrk, sbrk + alignedsz)` và gắn `vmaid`.

Hàm này tạo mô tả khoảng dự kiến; không tự cấp frame hoặc cập nhật `sbrk`.
Đường alloc hiện dùng `inc_vma_limit()` để thực hiện mapping.

### `validate_overlap_vm_area()`

- Kiểm tra khoảng **dự kiến** thay vì chỉ so khoảng cũ của VMA.
- Từ chối khoảng rỗng/đảo chiều và khoảng vượt giới hạn user của thiết kế hiện tại.
- Duyệt các VMA khác để phát hiện giao nhau.
- Phạm vi basic chỉ dùng `vmaid = 0`, với giới hạn user `1 << 56`.

### `inc_vma_limit()`

- Nhận số byte cần mở rộng và làm tròn lên bội số 4096.
- Kiểm tra giới hạn địa chỉ, số trang và overlap.
- Gọi `alloc_pages_range()` rồi `vmap_page_range()`.
- Nếu map lỗi, trả các frame vừa lấy; nếu thành công, giải phóng node quản lý tạm.
- Chỉ cập nhật `vm_end` sau khi thành công.
- Không cập nhật `sbrk`; việc đó thuộc `__alloc()`.

Đường mới gọi trực tiếp hai hàm trên để kiểm tra lỗi, không dựa vào xử lý lỗi
chưa đầy đủ trong `vm_map_ram()` cũ.

## 5. Chi tiết `src/mm-memphy.c`

### `MEMPHY_get_freefp()`

Trước đây node đầu bị `free()` nhưng số frame chưa được trả ra và đầu danh sách
chưa được cập nhật.

Đã thêm:

```c
*retfpn = fp->fpn;
mp->free_fp_list = fp->fp_next;
```

Có kiểm tra con trỏ kết quả `retfpn`. Dòng `free(fp)` có sẵn giải phóng node quản lý
sau khi đã lấy thông tin. Danh sách rỗng tiếp tục trả lỗi theo khung có sẵn.

Các hàm đọc/ghi vật lý khác trong file không được sửa; đường syscall mới thực hiện
kiểm tra giới hạn và quyền trước khi gọi chúng.

## 6. Chi tiết `src/libmem.c`

### `get_symrg_byid()`

- Thêm kiểm tra `mm == NULL`.
- Sửa điều kiện giới hạn từ `rgid > PAGING_MAX_SYMTBL_SZ` thành `rgid >= ...`.
- Tránh cho phép chỉ số bằng kích thước mảng.

### `__alloc()`

- Kiểm tra caller, memory context, kernel, con trỏ kết quả, VMA, size và region ID.
- Từ chối cấp lại vào region ID đang được dùng.
- Giới hạn một yêu cầu ở `INT32_MAX` byte để tương thích helper free-region có `int size`.
- Giữ nhánh lấy vùng từ free list có sẵn.
- Khi free list không đáp ứng, tính region mới từ `sbrk` bằng `addr_t`.
- Kiểm tra giới hạn user trước khi cộng địa chỉ.
- Chỉ gọi syscall `SYSMEM_INC_OP` nếu đầu mút region vượt `vm_end`.
- Kiểm tra trạng thái syscall; nếu lỗi, không công bố region hoặc tăng `sbrk`.
- Nếu thành công, lưu region vào `symrgtbl`, tăng `sbrk` và trả địa chỉ đầu vùng.
- Nhả `mmvm_lock` ở các nhánh thoát mới.

Ví dụ:

| Thao tác | Region mới | `sbrk` | `vm_end` |
| --- | --- | ---: | ---: |
| Khởi tạo | Chưa có | 0 | 0 |
| `alloc 5000 1` | `[0,5000)` | 5000 | 8192 |
| `alloc 100 2` | `[5000,5100)` | 5100 | 8192 |

### `pg_getpage()`

- Dùng `addr_t` cho page number và con trỏ nhận frame number.
- Đọc PTE từ tham số `mm`, thay vì bỏ qua nó để dùng `caller->mm`.
- Trả lỗi nếu trang chưa present hoặc đang swapped.
- Với trang resident, trích FPN từ PTE và trả thành công.

Mốc này cấp phát ngay vào RAM; chưa thực hiện page fault để nạp trang từ SWAP.

### `pg_getval()` và `pg_setval()`

- Đổi địa chỉ, page number và frame number sang kiểu phù hợp MM64.
- Thay cách tính page number của cấu hình cũ 256 byte bằng trang 4096 byte.
- Lấy PTE, kiểm tra resident và tính địa chỉ vật lý:

```text
page_number      = virtual_address / 4096
page_offset      = virtual_address % 4096
physical_address = frame_number * 4096 + page_offset
```

- Dùng syscall `17` với `SYSMEM_IO_READ` hoặc `SYSMEM_IO_WRITE`.
- Đọc kết quả từ `regs.a3` sau khi syscall thành công.
- Trả trạng thái syscall cho tầng trên.

### `__read()`

- Kiểm tra VMA ID, region ID, region đang tồn tại và offset trong region.
- Dùng khoảng `[rg_start, rg_end)`, nên offset phải nhỏ hơn kích thước region.
- Đọc qua memory context user của caller.
- Bảo vệ phần đọc bằng `mmvm_lock` và truyền kết quả thành công/thất bại.

### `libread()`

- Chỉ ghi vào biến kết quả nếu `__read()` thành công và con trỏ đích khác `NULL`.
- Chuyển qua `unsigned char` để byte `255` trả về là `255`, không bị mở rộng dấu thành `-1`.

### `__write()`

- Lấy region và VMA từ `caller->mm`, thay cho `caller->krnl->mm`.
- Kiểm tra region còn sống, VMA hợp lệ và offset không vượt vùng cấp phát.
- Gọi `pg_setval()` với memory context user.
- Trả trạng thái thực tế của thao tác ghi, thay vì luôn trả thành công.

`liballoc()` và `libwrite()` dùng các hàm bên dưới đã cập nhật; thân wrapper không
được viết lại. `__free()`, FIFO victim selection và thu hồi bộ nhớ khi tiến trình
kết thúc chưa được hoàn thiện trong đợt này.

## 7. Chi tiết `src/sys_mem.c`

### Thứ tự include

Thêm `#include "common.h"` trước `os-mm.h` để đọc `os-cfg.h` và bật cấu hình MM64
trước khi khai báo `addr_t` cùng các struct. Thứ tự cũ khiến file này hiểu layout
khác với các file đã đọc cấu hình trước đó.

### `__sys_memmap()`

- Thêm đường xử lý mới trước đoạn tạo PCB giả trong khung cũ.
- Tìm tiến trình thật bằng PID trong `krnl->running_list`.
- Kiểm tra tiến trình thuộc kernel đang nhận yêu cầu và có memory context hợp lệ.
- Với `SYSMEM_INC_OP`, mở rộng VMA user số `0` và trả trạng thái thực tế.
- Với IO, kiểm tra địa chỉ nằm trong RAM.
- Kiểm tra địa chỉ vật lý tương ứng với một byte thuộc region user còn sống của PID đó.
- Cho đọc/ghi khi có quyền; trả byte đọc được qua `regs.a3`.
- Từ chối PID không tìm thấy, truy cập trái quyền và thao tác ngoài phạm vi basic.

Đối số syscall vẫn là `krnl + PID + registers`. PCB được tra nội bộ phía kernel;
không truyền PCB của user làm đối số syscall. Đoạn cấp PCB giả cũ không còn được
thực thi trên đường xử lý mới.

## 8. Chi tiết `src/cpu.c`

Chỉ sửa nhánh READ khi bật `MM_PAGING`:

- Nhận byte bằng biến tạm `uint32_t value`.
- Kiểm tra chỉ số thanh ghi đích nằm trong mảng `proc->regs`.
- Gọi `libread()` và kiểm tra kết quả.
- Nếu thành công, gán `proc->regs[ins.arg_2] = value`.

Dòng cũ truyền `&ins.arg_2`, khiến kết quả nằm trong bản sao đối số lệnh thay vì
thanh ghi đích của tiến trình.

## 9. Luồng xử lý sau thay đổi

```text
ALLOC
cpu.run → liballoc → __alloc
  ├─ có free region: lấy vùng từ free list
  └─ cần vùng ở sbrk
       └─ nếu vượt vm_end:
            syscall 17 / INC → kernel tra PID → inc_vma_limit
              → lấy frame → map page vào mm user → tăng vm_end
       → lưu region → tăng sbrk

WRITE
cpu.run → libwrite → __write
  → kiểm tra region/offset → tính địa chỉ ảo
  → pg_setval → lấy FPN qua bảng trang → tính địa chỉ vật lý
  → syscall 17 / IO_WRITE → kiểm tra quyền → ghi RAM

READ
cpu.run → libread → __read
  → kiểm tra region/offset → tính địa chỉ ảo
  → pg_getval → lấy FPN qua bảng trang → tính địa chỉ vật lý
  → syscall 17 / IO_READ → kiểm tra quyền → đọc RAM
  → trả byte → ghi thanh ghi đích
```

## 10. Kiểm tra đã thực hiện

Đã build và chạy trên **source chính trong `src/`** bằng GCC MSYS2 UCRT64:

```powershell
python paging-basic/run_tests.py
```

Kết quả đã ghi nhận:

```text
source: PASS basic paging (615 checks)
```

615 là số assertion/điều kiện kiểm tra, không phải 615 kịch bản độc lập.
Bộ test dùng các module paging thật, dispatcher syscall thật và hàm CPU `run()`.
Test tự dựng memory context và running list để không phụ thuộc scheduler chưa xong.

Các trường hợp đã kiểm tra:

- Khởi tạo bảng trang rỗng và liên kết VMA.
- Frame số `0`.
- Region 5000 byte đi qua hai trang.
- Offset `4095`, `4096`, byte cuối region và byte `255`.
- Region thứ hai bắt đầu ở địa chỉ khác `0`, tận dụng phần trang còn dư.
- Hai PID có địa chỉ ảo giống nhau nhưng dữ liệu độc lập.
- Region ID sai, offset vượt vùng, size bằng `0`, cấp trùng region ID.
- Syscall truy cập frame của tiến trình khác hoặc phần byte không thuộc region.
- PID không tồn tại và địa chỉ vượt RAM.
- Không đủ frame: trả lỗi, không đổi region/`sbrk`/`vm_end`, trả lại frame tạm.
- Địa chỉ `1 << 48` để kiểm tra một nhánh PGD khác `0`.
- Địa chỉ non-canonical.
- Thực thi ALLOC/WRITE/READ và xác nhận thanh ghi đích, từ chối thanh ghi ngoài mảng.

Đối chiếu source với bản đã duyệt và kiểm tra các file ngoài phạm vi:

```powershell
python paging-basic/refresh_review.py
```

Kết quả audit đã ghi nhận sáu source thay đổi và 105 file được theo dõi còn nguyên.
Compiler vẫn có warning từ khung cũ/các đoạn được giữ lại. Chưa build và chạy
toàn bộ OS cùng scheduler, Verilator và DMA trong đợt kiểm tra này.

## 11. Những phần còn lại và giới hạn cần nhớ

- **Swap và replacement:** trang không resident hiện trả lỗi; chưa swap-in/out hoặc FIFO hoàn chỉnh.
- **Kernel memory:** chưa hoàn thiện kmalloc, helper kernel access và copy user/kernel.
- **DMA:** chưa triển khai hoặc tích hợp đường DMA.
- **Scheduler:** phải duy trì running list hợp lệ và loại bỏ PCB đã kết thúc để syscall tra PID đúng.
- **Nhiều CPU:** đồng bộ với scheduler và lifetime của PCB cần tích hợp riêng; khóa bộ nhớ không tự khóa danh sách scheduler.
- **Thu hồi:** chưa hoàn thiện free/process cleanup và thu hồi toàn bộ cây bảng trang.
- **PTE:** giữ format FPN 13 bit của khung bài; FPN vượt mask sẽ bị từ chối.
- **Cấp phát lỗi:** các bảng con rỗng có thể được giữ lại sau map thất bại; frame RAM tạm được trả lại.
- **VMA:** đường basic hiện chỉ dùng VMA user số `0`.
- **Tương thích:** người làm MM64 cần thống nhất cách lưu cây bảng trang bằng con trỏ của simulator.
- **Giữ khung cũ:** một số đoạn TODO mới trả về sớm; phần code cũ phía sau vẫn tồn tại để giữ các dòng ban đầu.

## 12. Vai trò các file trong `paging-basic/`

| File/thư mục | Mục đích |
| --- | --- |
| `HUONG_DAN.md` | Giải thích cách triển khai theo từng bước |
| `test_paging.c` | Bộ kiểm tra paging và CPU |
| `run_tests.py` | Build/chạy test trên source chính |
| `refresh_review.py` | Kiểm tra source khớp bản đã duyệt và audit phạm vi thay đổi |
| `original/` | Bản lưu năm file trước khi điền TODO; không có snapshot riêng của `cpu.c` |
| `review-src/` | Bản sao sáu source đã được thử và duyệt để đối chiếu |
| `required-fixes.patch` | Ghi lại các sửa **ngoài TODO** đã duyệt, không phải diff toàn bộ thay đổi |
| `before-sha256.json` | Hash các file được theo dõi trước thay đổi |
| `change-audit.json` | Trạng thái audit sau khi áp các sửa đã duyệt |
| `implement.py` | Script dùng một lần để tạo các bổ sung TODO ban đầu; không chạy lại |
| `build/` | Executable, bảng syscall dùng cho test và log build/test |

Các sửa ngoài TODO đã được áp dụng vào `src/`; không áp lại `required-fixes.patch`.
Log hiện tại là `build/source-compile.log` và `build/source-test.log`.
Log `todo-only` và `review-copy` là kết quả ở các giai đoạn trước đó.

## 13. Ví dụ để đọc và đối chiếu

```text
20 7
alloc 5000 1
write 65 1 0
write 66 1 4095
write 67 1 4096
read 1 0 2
read 1 4095 3
read 1 4096 4
```

Sau các lệnh, cần có `regs[2] = 65`, `regs[3] = 66`, `regs[4] = 67`.
Region `1` dài 5000 byte, `sbrk = 5000`, `vm_end = 8192`, được map bằng hai trang.
Nếu chạy ví dụ qua `./os`, scheduler của nhóm phải được hoàn thiện và cấu hình
đầu vào phải phù hợp parser hiện tại.

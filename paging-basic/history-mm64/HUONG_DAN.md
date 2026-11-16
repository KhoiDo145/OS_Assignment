# Paging cơ bản: alloc → write → read trên MM64

Phạm vi hiện tại là cấp phát ngay vào RAM (eager allocation), trang 4096 byte,
bảng trang 5 cấp tạo theo nhu cầu, đọc/ghi từng byte và kiểm tra quyền theo PID.
Khi không đủ frame thì trả lỗi và trả lại các frame vừa lấy.
Swap-in/out, page replacement, kmalloc, copy user/kernel và DMA là các mốc sau.

## Trạng thái source và bản sửa để xem xét

Ban đầu, năm file `src/mm64.c`, `src/mm-vm.c`, `src/mm-memphy.c`, `src/libmem.c`,
`src/sys_mem.c` được thêm code tại các TODO, giữ các dòng khung cũ. Một số block
kết thúc bằng `return` để phần khung chưa đúng phía sau không được thực thi.
Snapshot trước thay đổi ở `original/`.

**Sau khi bạn cho phép, các sửa cần thiết ngoài TODO đã được áp dụng vào source
chính.** Luồng alloc/read/write đã qua 615 assertion trên chính `src/`, bao gồm
syscall dispatcher và thực thi ALLOC/WRITE/READ qua CPU. Đây là kiểm tra module,
chưa phải kiểm tra toàn bộ OS cùng scheduler/DMA. Bản diff đã áp dụng được lưu
ở `required-fixes.patch`; bản đã duyệt để đối chiếu nằm ở `review-src/`.

Các sửa ngoài TODO đã được duyệt và áp dụng:

1. `sys_mem.c`: include `common.h` trước `os-mm.h` để cấu hình MM64 được đọc
   trước khi chọn kiểu `addr_t` và khai báo các cấu trúc. Nếu không, cùng một
   struct bị hiểu khác nhau ở các translation unit.
2. `libmem.c`: kiểm tra đối số alloc trước khi dùng; sửa giới hạn region ID;
   dùng địa chỉ/page/frame 64-bit và page size 4096 trong đường đọc/ghi;
   lấy memory context user trong `__write`; truyền trạng thái lỗi;
   chỉ trả byte đọc được khi đọc thành công và giữ giá trị byte 0..255.
3. `mm-vm.c`: tìm VMA bằng vòng lặp kiểm tra NULL an toàn.
4. `cpu.c`: nhận byte qua biến tạm rồi ghi vào `proc->regs[đích]`.
   Dòng cũ ghi vào bản sao của đối số lệnh.

Không áp dụng lại patch vì các sửa đã có trong source. Các hàm/khai báo ngoài
phạm vi basic còn có lỗi cũ; đây không phải bản hoàn thiện toàn bộ assignment.
`implement.py` là script dùng một lần để tạo các TODO ban đầu, không chạy lại.

## Đọc code theo thứ tự

### 1. Khởi tạo: `init_mm` trong `mm64.c`

- Cấp PGD 512 entry bằng 0: mỗi cấp có chỉ số 9 bit.
- Tạo VMA số 0, `vm_start = sbrk = vm_end = 0`.
- Free list, symbol table, FIFO và cache pool ban đầu rỗng.
- Chấp nhận `caller == NULL`, phù hợp lời gọi khởi tạo `os.mm`.
- Chưa cấp frame RAM cho user ở bước này.

Các entry trung gian chứa con trỏ của chương trình mô phỏng tới bảng con.
Đó là bộ nhớ quản lý của simulator, không phải địa chỉ frame RAM mô phỏng.
Entry ở cấp PT cuối cùng chứa PTE theo format có sẵn của bài.
Các trường `mm->p4d/pud/pmd/pt` để NULL; các nhánh thực sự đi qua PGD.
Khi ghép với người làm MM64, hai bên phải dùng cùng cách biểu diễn.

### 2. Frame RAM: `MEMPHY_get_freefp`

Lấy số frame ở node đầu của `free_fp_list`, cập nhật đầu danh sách rồi giải phóng
node quản lý cũ. Frame số 0 hợp lệ. Thao tác này không giải phóng dữ liệu RAM.

### 3. Bảng trang: `pte_get_entry`, `pte_set_entry`, `pte_set_fpn`

- Tách địa chỉ thành PGD/P4D/PUD/PMD/PT.
- Đọc: thiếu một nhánh thì trả entry 0.
- Ghi: tạo bảng con 512 entry nếu nhánh chưa tồn tại.
- Mapping resident: đặt present, chứa FPN, không đặt swapped.
- Xóa entry không tạo thêm bảng con.

Giữ format PTE của khung bài, vì vậy FPN hiện có 13 bit: không được âm thầm
cắt bớt FPN lớn hơn mask. Bản basic sẽ báo lỗi nếu không biểu diễn được frame.
Các bảng con rỗng có thể được giữ lại sau một lần map thất bại; frame RAM đã
lấy vẫn được trả lại. Việc thu gọn bảng trang trống là cải tiến riêng.

### 4. Cấp phát: `__alloc` → syscall INC → `inc_vma_limit`

1. Tìm free region đủ lớn (cơ chế có sẵn).
2. Nếu chưa có, dự kiến cấp khoảng `[sbrk, sbrk + size)`.
3. Chỉ gọi syscall mở rộng nếu đầu mút vượt `vm_end`.
4. Trong kernel, làm tròn phần mở rộng theo 4096, lấy frame, map vào mm user.
5. Nếu lỗi, hoàn tác frame và không tăng `sbrk/vm_end`.
6. Nếu thành công, lưu region và tăng `sbrk` theo số byte yêu cầu.

Ví dụ `alloc 5000 1` tạo region `[0,5000)`, `sbrk = 5000`, `vm_end = 8192`.
Sau đó `alloc 100 2` tận dụng trang đã map: region `[5000,5100)`, `vm_end`
vẫn bằng 8192. Với bản sửa đề xuất, mỗi yêu cầu bị giới hạn ở `INT32_MAX` byte
để tương thích helper free-region có tham số `int size`; địa chỉ vẫn là 64-bit.

### 5. Đọc/ghi: region → địa chỉ ảo → PTE → RAM

Region dùng khoảng nửa mở `[start,end)`, nên offset hợp lệ thỏa:

```c
offset < region->rg_end - region->rg_start
```

Địa chỉ được tính như sau:

```c
virtual_addr = region_start + offset;
pgn = virtual_addr / 4096;
off = virtual_addr % 4096;
physical_addr = fpn * 4096 + off;
```

Trang không present hoặc đang swapped bị từ chối ở mốc basic.
Sau syscall thành công, READ trả byte về biến kết quả, CPU đưa vào thanh ghi đích.

### 6. Syscall memmap

Wrapper truyền `krnl + PID + tham số`, không truyền PCB làm đối số syscall.
Handler tra PID trong `krnl->running_list`, rồi lấy memory context của đúng
tiến trình. Handler kiểm tra địa chỉ vật lý thực sự thuộc một byte trong region
user còn sống của PID này, tránh cho syscall IO truy cập RAM tùy ý.

Người làm scheduler phải duy trì running list hợp lệ và loại bỏ PCB đã kết thúc.
Test tự tạo running list chứa hai tiến trình; không thay scheduler của nhóm.
Việc đồng bộ với scheduler khi chạy nhiều CPU và độ ổn định lifetime của PCB
cần tích hợp riêng. Khóa bộ nhớ hiện tại không tự khóa được danh sách scheduler.

## Kiểm tra

Chạy từ thư mục assignment:

```powershell
python paging-basic/run_tests.py
python paging-basic/refresh_review.py
```

GCC cần có trong PATH; trên Windows dùng GCC MSYS2 UCRT64, trên Ubuntu dùng GCC.
Script build trực tiếp các module paging, syscall và CPU. Nó dùng dispatcher
`syscall.c` thật; danh sách syscall được sinh trong thư mục build riêng.
Không sửa Makefile hay cần build Verilator để chạy bài kiểm tra này.

Script hiện build và chạy bộ test trên source chính ở `src/`, phải PASS.
Các log `todo-only` và `review-copy` cũ trong build/ là kết quả trước khi bạn
duyệt sửa; log hiện tại là `source-compile.log` và `source-test.log`.
`refresh_review.py` kiểm tra source khớp bản đã duyệt và các file ngoài phạm vi
vẫn giữ nguyên; nó không ghi đè bản diff đã áp dụng.

Test bao gồm khởi tạo, frame 0, region không nằm ở địa chỉ 0, ranh giới 4095/4096,
byte 255, địa chỉ `1 << 48` để đi qua nhánh PGD khác 0, cách ly hai PID,
region/offset sai, syscall truy cập bộ nhớ tiến trình khác, hết frame và hoàn tác,
và thực thi ALLOC/WRITE/READ bằng `run()` với kiểm tra thanh ghi đích.
Đây là kiểm tra module; không phải demo toàn bộ OS cùng scheduler/DMA.
Compiler vẫn có warning từ khung cũ và các đoạn giữ nguyên; xem log trong build/.

Ví dụ chương trình dùng với source đã cập nhật:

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

Kết quả cần quan sát: `regs[2] = 65`, `regs[3] = 66`, `regs[4] = 67`.
Nếu chạy qua `./os`, scheduler của nhóm phải được hoàn thiện trước.

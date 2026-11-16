# Hướng dẫn hiện tại: Paging 32-bit

Phần triển khai đã chuyển về `src/mm.c`, dùng bảng trang một cấp và trang 256 byte.
`src/mm64.c` đã được khôi phục đúng bản gốc; không nằm trong phần việc này.

Đọc toàn bộ thay đổi và trạng thái trong [README_PAGING_CHANGES.md](../README_PAGING_CHANGES.md).

Chạy kiểm tra từ thư mục assignment:

```powershell
python paging-basic/run_tests.py
python paging-basic/refresh_review.py
```

Test chọn chế độ 32-bit bằng config32.h, không đổi os-cfg.h mặc định của nhóm.
Mốc hiện tại kiểm tra alloc/free/read/write và bảo vệ truy cập user theo PID.
Swap/replacement, kmalloc và copy user/kernel vẫn là các phần cần làm tiếp.

review-src/ và required-fixes.patch là bản MM64 cũ để tra lịch sử. Code làm việc
là src/. Hướng dẫn MM64 trước đó được lưu trong history-mm64/.
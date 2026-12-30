# Báo cáo: Sinh mã RISC-V cho trình biên dịch KPL

## 1. Tổng quan

### 1.1. Đặt vấn đề

Trình biên dịch KPL ban đầu sinh mã nhị phân cho máy ảo stack (`kplrun`). Mã này chỉ chạy được trên máy ảo đi kèm, không chạy trên một kiến trúc thực tế.

### 1.2. Mục tiêu

- Sinh trực tiếp hợp ngữ RISC-V (RV32IM), chạy được trên RARS.
- Giữ nguyên phần phân tích từ vựng, cú pháp và ngữ nghĩa.
- Output của chương trình giống với khi chạy trên máy ảo cũ.

### 1.3. Luồng xử lí

```
file .kpl -> scanner -> parser + kiểm tra ngữ nghĩa -> codegen -> file .s -> RARS
```

Mã được sinh ngay trong lúc phân tích cú pháp (một lượt), không dựng cây và không qua mã trung gian. Lệnh được ghi vào một bộ đệm chữ, cuối cùng ghi ra file.

## 2. Phương pháp thực hiện

### 2.1. Các vấn đề cần giải quyết

Máy ảo cũ tính toán trên stack: `ADD` tự lấy hai phần tử trên đỉnh. Trong khi đó, RISC-V thực hiện phép tính trên các thanh ghi được chỉ rõ, ví dụ `add t0, t0, t1`. Từ đó có ba vấn đề:

1. Lựa chọn thanh ghi để chứa giá trị tạm.
2. Tính địa chỉ biến khi không còn lệnh `LA`, `LV`.
3. Thực hiện nhảy và gọi hàm khi không còn `CALL`, `EP`, `EF`.

### 2.2. Lựa chọn phương án

| Phương án | Ưu | Nhược |
|---|---|---|
| Dịch từng lệnh stack sang RISC-V | Gần như không sửa parser | Mã dài, truy cập bộ nhớ liên tục |
| Cấp phát thanh ghi bằng bảng đánh dấu | Linh hoạt | Phải tự cấp và giải phóng |
| Cấp thanh ghi theo độ sâu | Đơn giản, dễ kiểm tra | Phải giải phóng đúng thứ tự ngược |
| Dựng cây biểu thức | Tối ưu tốt hơn | Sửa parser nhiều |

Phương án được chọn là **cấp theo độ sâu**. Biểu thức vốn được parser duyệt theo kiểu lồng nhau, nên giá trị sinh sau luôn được dùng trước, khớp với cách đếm độ sâu.

### 2.3. Các phần triển khai

| Phần | Nội dung | Mục |
|---|---|---|
| Thanh ghi và frame | Quy ước sử dụng, bố trí ô nhớ | 4, 5 |
| Biểu thức | Cấp thanh ghi, xử lí hằng số | 6, 7 |
| Truy cập dữ liệu | Biến, mảng, tham số | 8 |
| Điều khiển | Điều kiện, `IF`, `WHILE`, `FOR` | 9, 10 |
| Chương trình con | Gọi hàm, thủ tục, static link | 11 |

### 2.4. Thay đổi trong parser

| Chỗ | Trước | Sau |
|---|---|---|
| Vế trái | `compileLValue()` đẩy địa chỉ lên stack | `compileLValue(&lv)` ghi vị trí vào `lv` |
| `IF`, `WHILE` | Sinh lệnh nhảy rỗng rồi vá địa chỉ | Cấp nhãn trước, đặt nhãn sau |
| Điều kiện | `compileCondition()` để lại 0 hoặc 1 | `compileCondition(falseLabel)` nhảy luôn |
| Đầu khối | `J` qua chương trình con, rồi `INT` | Chương trình con sinh trước, nhãn đặt ngay trước thân |
| Gán nhiều biến | Cất vào ô nhớ tạm trong frame | Giữ trong thanh ghi |

Ví dụ `IF`:

```c
int elseLabel = genNewLabel();
compileCondition(elseLabel);
eat(KW_THEN);
compileStatement();
genLabel(elseLabel);
```

Nhãn chỉ là một số tăng dần, nên không cần biết trước địa chỉ đích. RARS tự tính khi hợp dịch.

## 3. Các file thay đổi

| File | Nội dung |
|---|---|
| `codegen.c`, `codegen.h` | Viết lại toàn bộ phần sinh mã |
| `parser.c`, `parser.h` | Gọi hàm sinh mã mới, dùng `LValue` và nhãn |
| `symtab.c`, `symtab.h` | `codeAddress` là số hiệu nhãn, khai báo kích thước kiểu |
| `error.c`, `error.h` | Thêm 3 lỗi |
| `Makefile` | Bỏ `instructions.o` |

## 4. Sử dụng thanh ghi

| Thanh ghi | Vai trò |
|---|---|
| `t0`, `t1`, `t3`-`t6`, `s1`-`s11` | 17 thanh ghi tính toán |
| `s0` | Đáy frame hiện tại |
| `sp` | Đỉnh stack |
| `ra` | Địa chỉ trở về |
| `t2` | Truyền static link khi gọi |
| `a0`-`a6` | Truyền tham số, `a0` còn chứa giá trị trả về |
| `a7` | Mã dịch vụ `ecall`, thanh ghi nháp khi số quá lớn |

## 5. Tổ chức frame

```
 0(s0)   giá trị trả về
 4(s0)   dynamic link (s0 cũ)
 8(s0)   địa chỉ trở về
12(s0)   static link
16(s0)   tham số, rồi biến cục bộ
```

Offset của một biến là `4 * localOffset` (lấy từ bảng ký hiệu).

Đầu chương trình con:

```
addi sp, sp, -20
sw   s0, 4(sp)
sw   ra, 8(sp)
sw   t2, 12(sp)
mv   s0, sp
sw   a0, 16(s0)
```

Cuối chương trình con:

```
lw   a0, 0(s0)        chỉ với hàm
lw   ra, 8(s0)
addi sp, s0, 20
lw   s0, 4(s0)
ret
```

Chương trình chính chỉ cấp frame, không lưu `ra` hay link, và kết thúc bằng `ecall` 10.

## 6. Cấp thanh ghi theo độ sâu

Biến `depth` cho biết đang giữ bao nhiêu giá trị tạm. Giá trị ở độ sâu `n` luôn nằm ở thanh ghi thứ `n`. Thêm giá trị thì tăng `depth`, dùng xong thì giảm.

Ví dụ `a + b * c`:

| Lệnh | depth sau lệnh |
|---|---|
| `lw t0, a` | 1 |
| `lw t1, b` | 2 |
| `lw t3, c` | 3 |
| `mul t1, t1, t3` | 2 |
| `add t0, t0, t1` | 1 |

Địa chỉ đang giữ (phần tử mảng, biến ở phạm vi ngoài, tham số `VAR`) cũng chiếm một mức độ sâu. Vì giải phóng theo thứ tự ngược, câu gán nhiều biến phải ghi hết giá trị trước rồi mới giải phóng địa chỉ.

## 7. Xử lí hằng số

Hằng số chưa được nạp vào thanh ghi ngay. Bộ sinh mã đánh dấu mức đó là hằng và đợi tới lúc dùng.

| Trường hợp | Mã sinh ra |
|---|---|
| Hai hằng (`2 * 3`) | Tính lúc biên dịch |
| `x + 5`, `x - 5` | `addi` (khi hằng vừa 12 bit) |
| `x * 8` | `slli` |
| `x + 0`, `x - 0`, `x * 1`, `x / 1` | Không sinh phép tính |
| Chỉ số mảng là hằng | Cộng vào offset |
| Gán hoặc so sánh với 0 | Dùng `zero` |

## 8. Biến, mảng, tham số

Vị trí của một ô nhớ được mô tả bằng `LValue` gồm thanh ghi cơ sở và offset.

- **Biến cục bộ:** cơ sở là `s0`.
- **Biến ở phạm vi ngoài:** đi theo static link (`lw t, 12(s0)`) đủ số cấp.
- **Mảng:** địa chỉ = đầu mảng + chỉ số * kích thước phần tử * 4. Mảng nhiều chiều cộng dần qua từng chỉ số.
- **Tham số `VAR`:** ô trong frame chứa địa chỉ biến thật, nên phải `lw` địa chỉ trước.

## 9. Biểu thức và điều kiện

`+ - * /` dùng `add`, `sub`, `mul`, `div`. Đảo dấu dùng `neg`. `SUM e1, e2, ...` là chuỗi phép cộng.

Lệnh nhánh của RISC-V chỉ nhảy được khoảng ±4KB, còn `j` nhảy xa hơn nhiều. Vì vậy điều kiện được sinh thành một nhánh ngắn bỏ qua lệnh `j`:

```
blt  zero, t0, L3     điều kiện đúng thì làm tiếp
j    L2               sai thì nhảy đi
L3:
```

## 10. Câu lệnh điều khiển

`IF c THEN s1 ELSE s2`

```
    c, sai thì tới Lelse
    s1
    j Lend
Lelse:
    s2
Lend:
```

`WHILE c DO s`

```
Lbegin:
    c, sai thì tới Lend
    s
    j Lbegin
Lend:
```

`FOR v := e1 TO e2 DO s`

```
    v := e1
Lbegin:
    nếu v > e2 thì tới Lend
    s
    v := v + 1
    j Lbegin
Lend:
```

Địa chỉ của `v` được tính một lần, còn `e2` được tính lại mỗi vòng.

## 11. Gọi hàm và thủ tục

1. Tính các đối số. Tham số trị lấy giá trị, tham số `VAR` lấy địa chỉ.
2. Chuyển đối số vào `a0`-`a6`.
3. Cất các thanh ghi đang dùng xuống stack (hằng số không cần cất).
4. Đặt `t2` là static link của chương trình được gọi.
5. `jal ra, Tên_số`.
6. Nạp lại thanh ghi. Nếu là hàm, chuyển `a0` vào mức độ sâu mới.

Ví dụ `a(.i.) := 1 + F(i)`, với `t0` đang giữ địa chỉ:

```
lw   t3, 36(s0)
mv   a0, t3
addi sp, sp, -4
sw   t0, 0(sp)
mv   t2, s0
jal  ra, F_1
lw   t0, 0(sp)
addi sp, sp, 4
mv   t3, a0
addi t1, t3, 1
sw   t1, 16(t0)
```

## 12. Ví dụ từ đầu đến cuối

```
PROGRAM EX;
VAR a : ARRAY(.5.) OF INTEGER; i : INTEGER;
FUNCTION F(n : INTEGER) : INTEGER;
BEGIN
  F := n * 4 + i
END;
BEGIN
  i := 2;
  a(.i.) := 1 + F(i);
  IF a(.2.) > 0 THEN CALL WRITEI(a(.2.))
END.
```

**Bước 1. Bảng ký hiệu.** 4 ô đầu frame dành riêng, nên `a` có offset 4 (byte 16), `i` có offset 9 (byte 36). Trong `F`, `n` ở byte 16.

**Bước 2. Thân hàm `F`.** `i` là biến ở ngoài nên phải đi theo static link.

```
lw   t0, 16(s0)       n
slli t0, t0, 2        n * 4
lw   t1, 12(s0)       frame bên ngoài
lw   t1, 36(t1)       i
add  t0, t0, t1
sw   t0, 0(s0)        giá trị trả về
```

**Bước 3. `i := 2`.**

```
li   t0, 2
sw   t0, 36(s0)
```

**Bước 4. `a(.i.) := 1 + F(i)`.**

| Lệnh | Ý nghĩa | depth |
|---|---|---|
| `lw t0, 36(s0)` | chỉ số `i` | 1 |
| `slli t0, t0, 2` và `add t0, s0, t0` | địa chỉ phần tử (chưa cộng 16) | 1 |
| (chưa sinh lệnh) | hằng `1` | 2 |
| `lw t3, 36(s0)` | đối số `i` | 3 |
| `mv a0, t3` | chuyển đối số | 2 |
| cất `t0`, `jal`, nạp lại | gọi `F` | 2 |
| `mv t3, a0` | kết quả | 3 |
| `addi t1, t3, 1` | `1 + F(i)` | 2 |
| `sw t1, 16(t0)` | ghi vào mảng | 0 |

Hằng `1` chiếm mức độ sâu 1 nhưng không nằm trong thanh ghi, nên khi gọi hàm chỉ phải cất `t0`.

**Bước 5. `IF`.**

```
lw   t0, 24(s0)       a(.2.), chỉ số hằng nên offset tính sẵn
blt  zero, t0, L3
j    L2
L3:
    (in a(.2.))
L2:
```

Chương trình in ra `11`.

## 13. Khó khăn và cách xử lí

| Vấn đề | Nguyên nhân | Cách xử lí |
|---|---|---|
| RARS báo nhánh ngoài tầm 12 bit | Thân `IF`, `FOR` quá dài | Nhánh ngắn bỏ qua một lệnh `j` |
| Gán nhiều biến vào mảng cần giải phóng sai thứ tự | Địa chỉ nằm dưới các giá trị trong dãy độ sâu | Ghi hết giá trị rồi mới giải phóng địa chỉ |
| Mất giá trị tạm khi gọi hàm | Hàm được gọi dùng lại cùng thanh ghi | Cất trước `jal`, nạp lại sau |

Hàm `F` ở trên cũng dùng `t0`, nên nếu không cất thì địa chỉ phần tử mảng sẽ bị ghi đè.

## 14. Vào ra

| KPL | `ecall` (`a7`) |
|---|---|
| `WRITEI` | 1 |
| `WRITEC` | 11 |
| `WRITELN` | 11 với ký tự xuống dòng |
| `READI` | 5 |
| `READC` | 12 |
| Kết thúc | 10 |

## 15. Cách chạy

```
make kplc
./kplc tests/example2.kpl out.s
java -jar rars1_6.jar nc out.s
make test RARS=rars1_6.jar
```

## 16. Kết luận

Bộ sinh mã mới đã chuyển được các cấu trúc của KPL sang hợp ngữ RISC-V chạy trên RARS, trong khi phần phân tích từ vựng, cú pháp và ngữ nghĩa gần như được giữ nguyên.

## 17. Tài liệu tham khảo

- Repo `kpl-riscv`: tham khảo và dùng lại phần lớn mã của bộ sinh mã (`rvgen.c`) cùng phần sửa parser. Phần thay đổi thêm: cấp thanh ghi theo độ sâu, xử lí hằng số, nhánh xa.
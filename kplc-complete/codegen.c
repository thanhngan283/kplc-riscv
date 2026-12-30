/*
 * codegen.c: bộ sinh mã RISC-V (RV32IM, chạy trên RARS) cho ngôn ngữ KPL.
 * Parser gọi các hàm gen...() ngay khi phân tích, mỗi hàm ghi lệnh hợp ngữ vào bộ đệm.
 * Cuối cùng serialize() ghi cả bộ đệm ra file .s.
 *
 * Quy ước thanh ghi:
 *   t0, t1, t3-t6, s1-s11 : 17 thanh ghi chứa giá trị tạm
 *   s0 : đáy khung (frame) hiện tại        sp : đỉnh ngăn xếp
 *   ra : địa chỉ trở về                    t2 : truyền static link
 *   a0-a6 : tham số (a0 còn là giá trị trả về)
 *   a7 : mã ecall, đồng thời làm nháp khi hằng quá 12 bit
 *
 * Bố trí một khung:
 *    0(s0) giá trị trả về
 *    4(s0) dynamic link (s0 của bên gọi)
 *    8(s0) địa chỉ trở về
 *   12(s0) static link (khung của khối bao ngoài)
 *   16(s0) trở đi: tham số rồi biến cục bộ
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include "codegen.h"
#include "reader.h"
#include "error.h"

extern SymTab* symtab;
extern Token* currentToken;

/* Bộ đệm chứa toàn bộ mã hợp ngữ: textLen là số ký tự đã ghi, textCap là sức chứa. */
static char* text = NULL;
static size_t textLen = 0, textCap = 0;

/*
 * Ghi một chuỗi định dạng (kiểu printf) vào cuối bộ đệm.
 * vsnprintf lần 1 chỉ để đo độ dài n; thiếu chỗ thì realloc gấp đôi; lần 2 mới ghi thật.
 * Phải va_copy vì một va_list chỉ duyệt được một lần.
 */
static void append(const char* fmt, va_list ap) {
  va_list ap2;
  int n;

  va_copy(ap2, ap);
  n = vsnprintf(NULL, 0, fmt, ap2);
  va_end(ap2);
  if (textLen + n + 1 > textCap) {
    textCap = (textLen + n + 1) * 2;
    text = (char*) realloc(text, textCap);
  }
  vsnprintf(text + textLen, n + 1, fmt, ap);
  textLen += n;
}

/* out(): ghi nguyên văn, dùng cho nhãn và dòng ghi chú. */
static void out(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  append(fmt, ap);
  va_end(ap);
}

/* emit(): ghi một lệnh, tự thụt 4 dấu cách và xuống dòng. */
static void emit(const char* fmt, ...) {
  va_list ap;
  out("    ");
  va_start(ap, fmt);
  append(fmt, ap);
  va_end(ap);
  out("\n");
}

/* Lỗi của chính bộ sinh mã (không phải lỗi của chương trình KPL), dừng ngay. */
static void internalError(const char* msg) {
  fprintf(stderr, "kplc: internal error: %s\n", msg);
  exit(1);
}

/*
 * Danh sách thanh ghi tạm, xếp theo độ sâu: giá trị ở độ sâu n nằm ở POOL[n].
 * Không có t2 vì t2 dành cho static link.
 */
static const char* POOL[] = {
  "t0", "t1", "t3", "t4", "t5", "t6",
  "s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11"
};
#define POOL_SIZE ((int) (sizeof(POOL) / sizeof(POOL[0])))

/*
 * Ngăn xếp giá trị tạm lúc biên dịch (chỉ tồn tại trong trình biên dịch, không phải trong .s).
 *   depth         : đang giữ bao nhiêu giá trị
 *   isConst[i]    : mức i có phải hằng chưa nạp vào thanh ghi không
 *   constValue[i] : giá trị của hằng đó
 */
static int isConst[POOL_SIZE];
static int constValue[POOL_SIZE];
static int depth = 0;

/* Một toán hạng vừa lấy ra: hằng hay không, giá trị hằng, và mức (slot) của nó. */
typedef struct {
  int isConst;
  int value;
  int slot;
} Operand;

/* Đổi số mức thành tên thanh ghi. Quy ước -1 nghĩa là s0. */
static const char* R(int r) {
  return r < 0 ? "s0" : POOL[r];
}

/*
 * Chiếm thêm một mức và trả về số thứ tự của mức đó.
 * Hết 17 thanh ghi thì báo lỗi (chưa làm spill, tức là chưa đẩy tạm xuống bộ nhớ).
 */
static int pushSlot(void) {
  if (depth >= POOL_SIZE)
    error(ERR_OUT_OF_REGISTERS, currentToken->lineNo, currentToken->colNo);
  isConst[depth] = 0;
  return depth++;
}

/* Đẩy một hằng: chỉ ghi nhớ giá trị, chưa sinh lệnh nào. */
static void pushConst(int value) {
  int i = pushSlot();
  isConst[i] = 1;
  constValue[i] = value;
}

/* Lấy giá trị trên cùng ra (giảm depth). Vào sau ra trước. */
static Operand popOperand(void) {
  Operand x;
  if (depth == 0) internalError("operand stack underflow");
  depth--;
  x.slot = depth;
  x.isConst = isConst[depth];
  x.value = constValue[depth];
  return x;
}

/* Bảo đảm toán hạng nằm trong thanh ghi. Nếu còn là hằng thì giờ mới sinh li. */
static const char* toReg(Operand x) {
  if (x.isConst) emit("li   %s, %d", R(x.slot), x.value);
  return R(x.slot);
}

static int isZero(Operand x) {
  return x.isConst && x.value == 0;
}

/* Dùng làm toán hạng nguồn: hằng 0 thì dùng thẳng thanh ghi zero, khỏi nạp. */
static const char* source(Operand x) {
  return isZero(x) ? "zero" : toReg(x);
}

/* Chuyển toán hạng vào một thanh ghi cụ thể (a0, a1, ...): hằng dùng li, còn lại dùng mv. */
static void moveTo(const char* rd, Operand x) {
  if (x.isConst)
    emit("li   %s, %d", rd, x.value);
  else
    emit("mv   %s, %s", rd, R(x.slot));
}

/*
 * Trả về k nếu v = 2^k, ngược lại -1.
 * (v & (v - 1)) == 0 đúng khi v chỉ có một bit 1. Ví dụ 8 = 1000, 7 = 0111, AND ra 0.
 */
static int log2Of(int v) {
  int k = 0;
  if (v <= 0 || (v & (v - 1)) != 0) return -1;
  while ((1 << k) < v) k++;
  return k;
}

/*
 * Gấp hằng: tính luôn phép toán lúc biên dịch.
 * Cộng, trừ, nhân làm trên unsigned để tràn số quay vòng 32 bit giống RISC-V,
 * tránh hành vi không xác định của int trong C.
 */
static int fold(enum BinaryOp op, int a, int b) {
  unsigned x = a, y = b;
  switch (op) {
  case GEN_ADD: return (int) (x + y);
  case GEN_SUB: return (int) (x - y);
  case GEN_MUL: return (int) (x * y);
  default: return a / b;
  }
}

/* Hằng đi kèm lệnh (immediate) của RISC-V chỉ có 12 bit: từ -2048 đến 2047. */
static int fitsImm12(int v) {
  return v >= -2048 && v <= 2047;
}

/* rd = rs + imm. Hằng vừa 12 bit dùng addi; lớn hơn thì nạp vào a7 rồi add. */
static void addImm(const char* rd, const char* rs, int imm) {
  if (fitsImm12(imm))
    emit("addi %s, %s, %d", rd, rs, imm);
  else {
    emit("li   a7, %d", imm);
    emit("add  %s, %s, a7", rd, rs);
  }
}

/*
 * Sinh lw/sw dạng "op reg, offset(base)".
 * Offset quá 12 bit (ví dụ mảng lớn) thì tính địa chỉ vào a7 trước rồi truy cập 0(a7).
 */
static void memOp(const char* op, const char* reg, int offset, const char* base) {
  if (fitsImm12(offset))
    emit("%-4s %s, %d(%s)", op, reg, offset, base);
  else {
    emit("li   a7, %d", offset);
    emit("add  a7, a7, %s", base);
    emit("%-4s %s, 0(a7)", op, reg);
  }
}

/* Bộ đếm để cấp số hiệu nhãn, mỗi nhãn một số nên không trùng. */
static int labelCount = 0;

/*
 * Khởi tạo trước khi dịch. Lệnh đầu tiên là "j main" vì mã của thủ tục, hàm
 * được sinh trước thân chương trình chính, mà RARS chạy từ dòng đầu của .text.
 */
void initCodeBuffer(void) {
  textLen = 0;
  labelCount = 0;
  depth = 0;
  out(".text\n");
  emit("j    main");
}

/* Đổ bộ đệm ra một file (hoặc ra màn hình). */
static void writeCode(FILE* f) {
  if (textLen > 0) fwrite(text, 1, textLen, f);
}

/* Ghi mã ra file .s. */
int serialize(char* fileName) {
  FILE* f = fopen(fileName, "w");
  if (f == NULL) return IO_ERROR;
  writeCode(f);
  fclose(f);
  return IO_SUCCESS;
}

/* In mã ra màn hình (tùy chọn -dump). */
void printCodeBuffer(void) {
  writeCode(stdout);
}

/* Giải phóng bộ đệm. */
void cleanCodeBuffer(void) {
  free(text);
  text = NULL;
  textLen = textCap = 0;
}

/*
 * Cấp nhãn: chỉ lấy một số mới, chưa ghi gì ra.
 * Nhờ vậy nhảy tới phía trước được: xin số trước, đặt nhãn sau, RARS tự tính địa chỉ.
 */
int genNewLabel(void) {
  return ++labelCount;
}

/* Đặt nhãn "Ln:" tại vị trí hiện tại. */
void genLabel(int label) {
  out("L%d:\n", label);
}

/* Nhảy không điều kiện tới nhãn. */
void genJump(int label) {
  emit("j    L%d", label);
}

/*
 * Tên nhãn của thủ tục, hàm: TÊN_số, ví dụ SWAP_1.
 * Gắn thêm số để hai thủ tục trùng tên ở hai khối khác nhau không đụng nhau.
 */
static void subLabelName(Object* sub, char* buf) {
  int id = (sub->kind == OBJ_FUNCTION) ? sub->funcAttrs->codeAddress : sub->procAttrs->codeAddress;
  sprintf(buf, "%s_%d", sub->name, id);
}

/* Lấy phạm vi (scope) của chương trình, thủ tục hoặc hàm. */
static Scope* scopeOf(Object* owner) {
  switch (owner->kind) {
  case OBJ_FUNCTION: return owner->funcAttrs->scope;
  case OBJ_PROCEDURE: return owner->procAttrs->scope;
  default: return owner->progAttrs->scope;
  }
}

/*
 * Mở đầu một khối (prologue), gọi ngay trước BEGIN.
 * frameSize tính theo số ô 4 byte, gồm cả 4 ô đầu cố định.
 * Chương trình chính: chỉ cấp khung và đặt s0.
 * Thủ tục, hàm: cấp khung, cất s0 cũ, ra, static link (bên gọi đưa trong t2),
 * đặt s0 mới rồi chép tham số từ a0-a6 vào khung.
 */
void genBlockBegin(Object* owner) {
  Scope* scope = scopeOf(owner);
  int frameBytes = 4 * scope->frameSize;
  char name[MAX_IDENT_LEN + 16];
  char argReg[12];
  ObjectNode* node;
  int i = 0;

  if (depth != 0) internalError("registers in use at block start");

  if (owner->kind == OBJ_PROGRAM) {
    out("\n# PROGRAM %s\n", owner->name);
    out("main:\n");
    addImm("sp", "sp", -frameBytes);
    emit("mv   s0, sp");
    return;
  }

  node = (owner->kind == OBJ_FUNCTION) ? owner->funcAttrs->paramList : owner->procAttrs->paramList;
  subLabelName(owner, name);
  out("\n# %s %s\n", owner->kind == OBJ_FUNCTION ? "FUNCTION" : "PROCEDURE", owner->name);
  out("%s:\n", name);
  addImm("sp", "sp", -frameBytes);
  emit("sw   s0, 4(sp)");
  emit("sw   ra, 8(sp)");
  emit("sw   t2, 12(sp)");
  emit("mv   s0, sp");
  for (; node != NULL; node = node->next, i++) {
    if (i >= MAX_PARAMS)
      error(ERR_TOO_MANY_PARAMETERS, currentToken->lineNo, currentToken->colNo);
    sprintf(argReg, "a%d", i);
    memOp("sw", argReg, 4 * node->object->paramAttrs->localOffset, "s0");
  }
}

/*
 * Kết thúc khối (epilogue).
 * Chương trình chính: ecall 10 để thoát.
 * Hàm: đưa giá trị trả về ở 0(s0) vào a0.
 * Sau đó lấy lại ra, trả sp, lấy lại s0 cũ rồi ret.
 * Phải đọc các ô qua s0 xong mới ghi đè s0.
 */
void genBlockEnd(Object* owner) {
  Scope* scope = scopeOf(owner);

  if (depth != 0) internalError("register stack not empty at block end");

  if (owner->kind == OBJ_PROGRAM) {
    emit("li   a7, 10");
    emit("ecall");
    return;
  }
  if (owner->kind == OBJ_FUNCTION)
    emit("lw   a0, 0(s0)");
  emit("lw   ra, 8(s0)");
  addImm("sp", "s0", 4 * scope->frameSize);
  emit("lw   s0, 4(s0)");
  emit("ret");
}

/*
 * Đếm từ khối hiện tại phải đi ra ngoài mấy cấp mới tới khối khai báo đối tượng.
 * 0 nghĩa là khai báo ngay trong khối đang dịch.
 */
static int nestedLevel(Scope* scope) {
  int level = 0;
  Scope* tmp = symtab->currentScope;
  while (tmp != scope) {
    tmp = tmp->outer;
    level++;
  }
  return level;
}

/*
 * Tìm khung chứa biến. Cùng cấp thì dùng s0 (trả về -1, không sinh lệnh).
 * Khác cấp thì đi theo static link: mỗi cấp một lệnh lw ...12(...),
 * kết quả nằm trong một thanh ghi tạm.
 */
static int frameBase(Scope* scope) {
  int level = nestedLevel(scope);
  int r;

  if (level == 0) return -1;
  r = pushSlot();
  emit("lw   %s, 12(s0)", R(r));
  while (--level > 0)
    emit("lw   %s, 12(%s)", R(r), R(r));
  return r;
}

/*
 * Xác định vị trí của một chỗ có thể ghi vào, dưới dạng offset(base).
 *   Biến thường : khung chứa biến, offset = 4 * localOffset.
 *   Tham biến   : ô trong khung chứa ĐỊA CHỈ biến thật, nên lw địa chỉ đó ra làm base, offset = 0.
 *   Tên hàm     : ghi giá trị trả về vào ô 0 của khung hàm.
 */
void genLValue(Object* obj, LValue* lv) {
  int r;

  switch (obj->kind) {
  case OBJ_VARIABLE:
    lv->base = frameBase(obj->varAttrs->scope);
    lv->offset = 4 * obj->varAttrs->localOffset;
    break;
  case OBJ_PARAMETER:
    lv->base = frameBase(obj->paramAttrs->scope);
    lv->offset = 4 * obj->paramAttrs->localOffset;
    /* Nếu base đã là thanh ghi tạm thì dùng lại, không thì xin mức mới. */
    if (obj->paramAttrs->kind == PARAM_REFERENCE) {
      r = (lv->base >= 0) ? lv->base : pushSlot();
      memOp("lw", R(r), lv->offset, R(lv->base));
      lv->base = r;
      lv->offset = 0;
    }
    break;
  case OBJ_FUNCTION:
    lv->base = frameBase(obj->funcAttrs->scope);
    lv->offset = 0;
    break;
  default:
    internalError("not an lvalue");
  }
}

/*
 * Tính địa chỉ phần tử mảng. Chỉ số đang ở đỉnh ngăn xếp.
 * Địa chỉ = đầu mảng + chỉ số * elementSize * 4 (chỉ số bắt đầu từ 0, không kiểm tra biên).
 * Mảng nhiều chiều: hàm này được gọi một lần cho mỗi chỉ số, cộng dồn.
 */
void genIndex(LValue* lv, int elementSize) {
  Operand index = popOperand();
  int bytes = 4 * elementSize;
  int shift = log2Of(bytes);
  const char* idx;

  /* Chỉ số hằng: cộng thẳng vào offset, không sinh lệnh nào. */
  if (index.isConst) {
    lv->offset += bytes * index.value;
    return;
  }
  /* Nhân chỉ số với số byte: lũy thừa của 2 thì dịch trái, còn lại dùng mul. */
  idx = R(index.slot);
  if (shift >= 0)
    emit("slli %s, %s, %d", idx, idx, shift);
  else {
    emit("li   a7, %d", bytes);
    emit("mul  %s, %s, a7", idx, idx);
  }

  /*
   * Đã có base là thanh ghi thì cộng dồn vào đó.
   * Chưa có (base là s0) thì thanh ghi chỉ số trở thành thanh ghi địa chỉ.
   */
  if (lv->base >= 0)
    emit("add  %s, %s, %s", R(lv->base), R(lv->base), idx);
  else {
    emit("add  %s, s0, %s", idx, idx);
    lv->base = pushSlot();
  }
}

/* Đọc giá trị vào một mức mới, giữ lại địa chỉ (FOR còn dùng tiếp). */
void genLoad(LValue* lv) {
  int r = pushSlot();
  memOp("lw", R(r), lv->offset, R(lv->base));
}

/* Đọc giá trị và không cần địa chỉ nữa: nạp đè lên chính thanh ghi địa chỉ để đỡ tốn mức. */
void genLoadFree(LValue* lv) {
  if (lv->base >= 0)
    memOp("lw", R(lv->base), lv->offset, R(lv->base));
  else
    genLoad(lv);
}

/* Lấy giá trị trên đỉnh và ghi vào vị trí lv. */
void genStore(LValue* lv) {
  Operand x = popOperand();
  memOp("sw", source(x), lv->offset, R(lv->base));
}

/* Đẩy ĐỊA CHỈ (không phải giá trị) lên đỉnh, dùng khi truyền tham biến. */
void genPushAddress(LValue* lv) {
  int r = lv->base;

  if (r >= 0) {
    if (lv->offset != 0) addImm(R(r), R(r), lv->offset);
  } else {
    r = pushSlot();
    addImm(R(r), "s0", lv->offset);
  }
}

/*
 * Trả lại mức mà địa chỉ đang chiếm. Phải gọi theo thứ tự ngược lúc cấp,
 * nên câu gán nhiều biến ghi hết giá trị trước rồi mới giải phóng địa chỉ.
 */
void genFreeLValue(LValue* lv) {
  if (lv->base >= 0) depth--;
  lv->base = -1;
}

/* Gặp số hoặc hằng trong biểu thức. */
void genConst(int value) {
  pushConst(value);
}

/*
 * Phép + - * /. Lấy b (đỉnh) rồi a, kết quả nằm ở mức của a.
 * Lần lượt thử: gấp hằng, đưa hằng sang bên phải, bỏ phép vô ích,
 * dùng addi hoặc slli, cuối cùng mới dùng lệnh hai thanh ghi.
 */
void genBinary(enum BinaryOp op) {
  static const char* NAMES[] = { "add", "sub", "mul", "div" };
  Operand b = popOperand();
  Operand a = popOperand();
  Operand tmp;
  const char* rd;
  const char* ra;
  const char* rb;
  int dest = a.slot;

  /* Cả hai là hằng thì tính luôn. Không gấp khi chia cho 0 hoặc -1 (tránh lỗi lúc biên dịch). */
  if (a.isConst && b.isConst && (op != GEN_DIV || (b.value != 0 && b.value != -1))) {
    pushConst(fold(op, a.value, b.value));
    return;
  }
  /* Cộng và nhân có tính giao hoán: đổi chỗ để hằng nằm ở b. Trừ và chia thì không đổi được. */
  if (a.isConst && (op == GEN_ADD || op == GEN_MUL)) {
    tmp = a;
    a = b;
    b = tmp;
  }
  /* Chiếm lại đúng mức của a để chứa kết quả. */
  pushSlot();
  rd = R(dest);
  ra = toReg(a);

  if (b.isConst) {
    /* x+0, x-0, x*1, x/1: không cần tính, chỉ mv nếu giá trị đang ở thanh ghi khác. */
    if (((op == GEN_ADD || op == GEN_SUB) && b.value == 0) ||
        ((op == GEN_MUL || op == GEN_DIV) && b.value == 1)) {
      if (a.slot != dest) emit("mv   %s, %s", rd, ra);
      return;
    }
    if (op == GEN_ADD && fitsImm12(b.value)) {
      emit("addi %s, %s, %d", rd, ra, b.value);
      return;
    }
    /* Không có lệnh subi nên x - c viết thành addi x, -c (vì vậy khoảng hằng lệch đi 1). */
    if (op == GEN_SUB && b.value >= -2047 && b.value <= 2048) {
      emit("addi %s, %s, %d", rd, ra, -b.value);
      return;
    }
    if (op == GEN_MUL && log2Of(b.value) > 0) {
      emit("slli %s, %s, %d", rd, ra, log2Of(b.value));
      return;
    }
  }
  rb = toReg(b);
  emit("%-4s %s, %s, %s", NAMES[op], rd, ra, rb);
}

/* Đổi dấu (dấu trừ một ngôi). */
void genNeg(void) {
  Operand a = popOperand();

  if (a.isConst) {
    pushConst((int) (0u - (unsigned) a.value));
    return;
  }
  pushSlot();
  emit("neg  %s, %s", R(a.slot), R(a.slot));
}

/* Cộng 1 vào đỉnh, dùng cho biến chạy của FOR. */
void genIncrement(void) {
  emit("addi %s, %s, 1", R(depth - 1), R(depth - 1));
}

/*
 * Sinh điều kiện cho IF, WHILE, FOR: điều kiện SAI thì nhảy tới label.
 * Viết thành hai lệnh:
 *     b<điều kiện đúng> a, b, Lskip
 *     j label
 *   Lskip:
 * vì lệnh nhánh chỉ nhảy được khoảng 4KB, còn j nhảy xa hơn (khoảng 1MB).
 * RISC-V không có nhánh > và <= nên đảo hai toán hạng: a > b chính là b < a.
 */
void genJumpIfFalse(TokenType comparator, int label) {
  Operand y = popOperand();
  Operand x = popOperand();
  const char* a = source(x);
  const char* b = source(y);
  int skip = genNewLabel();

  switch (comparator) {
  case SB_EQ:  emit("beq  %s, %s, L%d", a, b, skip); break;
  case SB_NEQ: emit("bne  %s, %s, L%d", a, b, skip); break;
  case SB_LT:  emit("blt  %s, %s, L%d", a, b, skip); break;
  case SB_GE:  emit("bge  %s, %s, L%d", a, b, skip); break;
  case SB_GT:  emit("blt  %s, %s, L%d", b, a, skip); break;
  case SB_LE:  emit("bge  %s, %s, L%d", b, a, skip); break;
  default: internalError("bad comparator");
  }
  genJump(label);
  genLabel(skip);
}

/*
 * Gọi thủ tục hoặc hàm, theo thứ tự:
 *   1. chuyển đối số vào a0-a6
 *   2. cất các thanh ghi đang giữ giá trị (bên gọi tự cất)
 *   3. đặt static link vào t2
 *   4. jal (địa chỉ trở về được ghi vào ra)
 *   5. lấy lại thanh ghi, nếu là hàm thì nhận kết quả từ a0
 */
void genCall(Object* sub, int argCount) {
  Scope* outer = (sub->kind == OBJ_FUNCTION) ? sub->funcAttrs->scope->outer : sub->procAttrs->scope->outer;
  int level = nestedLevel(outer);
  int savedCount = 0;
  char name[MAX_IDENT_LEN + 16];
  int i, r;

  /* Đối số cuối nằm trên đỉnh nên lấy ngược từ cuối. */
  for (i = argCount - 1; i >= 0; i--) {
    char argReg[12];
    sprintf(argReg, "a%d", i);
    moveTo(argReg, popOperand());
  }

  /*
   * Hàm được gọi cũng dùng t0, t1, ... nên giá trị đang tính dở phải cất xuống stack.
   * Hằng chưa nạp vào thanh ghi nên không cần cất.
   */
  for (i = 0; i < depth; i++)
    if (!isConst[i]) savedCount++;
  if (savedCount > 0) {
    emit("addi sp, sp, %d", -4 * savedCount);
    for (i = 0, r = 0; i < depth; i++)
      if (!isConst[i]) emit("sw   %s, %d(sp)", R(i), 4 * r++);
  }

  /*
   * Static link = khung của khối NƠI KHAI BÁO chương trình được gọi (không phải bên gọi).
   * Khai báo ngay trong khối hiện tại: chính là s0. Nếu không thì đi ngược static link.
   */
  if (level == 0)
    emit("mv   t2, s0");
  else {
    emit("lw   t2, 12(s0)");
    while (--level > 0)
      emit("lw   t2, 12(t2)");
  }

  subLabelName(sub, name);
  emit("jal  ra, %s", name);

  if (savedCount > 0) {
    for (i = 0, r = 0; i < depth; i++)
      if (!isConst[i]) emit("lw   %s, %d(sp)", R(i), 4 * r++);
    emit("addi sp, sp, %d", 4 * savedCount);
  }

  if (sub->kind == OBJ_FUNCTION) {
    r = pushSlot();
    emit("mv   %s, a0", R(r));
  }
}

/* In: đưa giá trị vào a0, mã dịch vụ vào a7 rồi ecall. */
static void writeService(int service) {
  moveTo("a0", popOperand());
  emit("li   a7, %d", service);
  emit("ecall");
}

/* Đọc: ecall xong kết quả ở a0, chép vào một mức mới. */
static void readService(int service) {
  int r;
  emit("li   a7, %d", service);
  emit("ecall");
  r = pushSlot();
  emit("mv   %s, a0", R(r));
}

/* Mã ecall của RARS: 1 in số, 11 in ký tự, 5 đọc số, 12 đọc ký tự. */
void genWriteI(void) { writeService(1); }
void genWriteC(void) { writeService(11); }
void genReadI(void) { readService(5); }
void genReadC(void) { readService(12); }

/* Xuống dòng = in ký tự có mã 10. */
void genWriteLn(void) {
  emit("li   a0, 10");
  emit("li   a7, 11");
  emit("ecall");
}
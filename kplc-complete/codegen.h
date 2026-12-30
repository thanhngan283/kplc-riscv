#ifndef __CODEGEN_H__
#define __CODEGEN_H__

#include <stdio.h>
#include "symtab.h"
#include "token.h"

#define MAX_PARAMS 7

typedef struct {
  int base;
  int offset;
} LValue;

enum BinaryOp { GEN_ADD, GEN_SUB, GEN_MUL, GEN_DIV };

void initCodeBuffer(void);
int serialize(char* fileName);
void printCodeBuffer(void);
void cleanCodeBuffer(void);

int genNewLabel(void);
void genLabel(int label);
void genJump(int label);

void genBlockBegin(Object* owner);
void genBlockEnd(Object* owner);

void genLValue(Object* obj, LValue* lv);
void genIndex(LValue* lv, int elementSize);
void genLoad(LValue* lv);
void genLoadFree(LValue* lv);
void genStore(LValue* lv);
void genPushAddress(LValue* lv);
void genFreeLValue(LValue* lv);

void genConst(int value);
void genBinary(enum BinaryOp op);
void genNeg(void);
void genIncrement(void);
void genJumpIfFalse(TokenType comparator, int label);

void genCall(Object* sub, int argCount);
void genWriteI(void);
void genWriteC(void);
void genWriteLn(void);
void genReadI(void);
void genReadC(void);

#endif

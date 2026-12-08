/**
 * Virtual machine
 */

#ifndef CLOX_VM_H
#define CLOX_VM_H

#include "common.h"
#include "object.h"
#include "value.h"
#include "table.h"

/**
 * Define maximum size of the stack and its call frames
 */
#define FRAMES_MAX	64
#define STACK_MAX 	(FRAMES_MAX * UINT8_COUNT)

/**
 * Frame of the call stack
 * Contains a function and its local variables
 */
typedef struct {
	ObjFunction* function;
	// Instruction pointer
	uint8_t* ip;
	Value* slots;
} CallFrame;

/**
 * Virtual machine data structure
 * Executes an array of bytecode chunks
 */
typedef struct {
	// Array of call frames
	CallFrame frames[FRAMES_MAX];
	size_t frameCount;

	// Value stack
	Value stack[STACK_MAX];
	Value* stackTop;
	// Table of global variables
	Table globals;
	// Table of interned strings
	Table strings;
	// Pointer to start of Obj linked list
	Obj* objects;
} VM;

/**
 * Interpreter result enumerator
 * Contains possible results after interpreting a chunk
 */
typedef enum {
	INTERPRET_OK,
	INTERPRET_COMPILE_ERROR,
	INTERPRET_RUNTIME_ERROR
} InterpretResult;

/**
 * Get external reference to global vm
 */
extern VM vm;

/**
 * Virtual machine initializer
 */
void initVM();

/**
 * Virtual machine deallocator
 */
void freeVM();

/**
 * Push a value to the top of the stack
 */
void push(Value value);

/**
 * Pop a value from the top of the stack
 */
Value pop();

/**
 * Virtual machine entry point
 * Begins interpreting code for execution
 * Returns a result from the InterpretResult enum
 */
InterpretResult interpret(const char* source);

#endif

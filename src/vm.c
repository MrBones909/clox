/**
 * Virtual machine implementations
 */

#include <time.h>
#include <stdarg.h>
#include <string.h>

#include "debug.h"
#include "object.h"
#include "memory.h"
#include "compiler.h"
#include "vm.h"

// Single global virtual machine instance
VM vm;

// Native clock function
static Value clockNative(size_t argCount, Value* args) {
	return NUMBER_VAL((double)clock() / CLOCKS_PER_SEC);
}

// Reset stack pointer to beginning of array
static void resetStack() {
	vm.stackTop   = vm.stack;
	vm.frameCount = 0;
}

// Handle errors during interpreter runtime
// Can take an arbitrary number of arguments
static void runtimeError(const char* format, ...) {
	// List of arbitrary args
	va_list args;
	// Start of arbitrary args
	va_start(args, format);
	// Print that takes explicit va_list
	vfprintf(stderr, format, args);
	// End of arbitrary args
	va_end(args);
	// Add newline to stderr output
	fputs("\n", stderr);

	// Output stack trace
	for (size_t i = vm.frameCount - 1; i >= 0; i--) {
		CallFrame* frame 		= &vm.frames[i];
		ObjFunction* function	= frame->closure->function;
		size_t instruction		= frame->ip - function->chunk.code - 1;
		fprintf(stderr, "[line %zu] in ", function->chunk.lines[instruction]);
		if (function->name == NULL) {
			fprintf(stderr, "script\n");
		} else {
			fprintf(stderr, "%s()\n", function->name->chars);
		}
	}

	// Reset stack
	resetStack();
}

// Define a new native function with C function pointer
static void defineNative(const char* name, NativeFn function) {
	push(OBJ_VAL(copyString(name, strlen(name))));
	push(OBJ_VAL(newNative(function)));
	tableSet(&vm.globals, AS_STRING(vm.stack[0]), vm.stack[1]);
	pop();
	pop();
}

// Initialize vm
void initVM() {
	resetStack();
	vm.objects = NULL;
	initTable(&vm.globals);
	initTable(&vm.strings);

	// Define native functions
	defineNative("clock", clockNative);
}

// Free vm
void freeVM() {
	// Free global variables
	freeTable(&vm.globals);
	// Free internal strings
	freeTable(&vm.strings);
	// Free all remaining objects
	freeObjects();
}

// Push value to stack
void push(Value value) {
	// Add value to ontop of stack
	*vm.stackTop = value;
	// Move pointer past value
	vm.stackTop++;
}

// Pop value from stack
Value pop() {
	// Decrement stack pointer to value
	vm.stackTop--;
	// Return value
	return *vm.stackTop;
}

// Peek at a value at the given location in the stack
static Value peek(size_t distance) {
	return vm.stackTop[-1 - distance];
}

// Interpret function call
static bool call(ObjClosure* closure, size_t argCount) {
	// Handle wrong amount of arguments
	if (argCount != closure->function->arity) {
		runtimeError("Expected %d but got %zu.", closure->function->arity, argCount);
		return false;
	}

	// Handle stack overflow from too many call frames
	if (vm.frameCount == FRAMES_MAX) {
		runtimeError("Stack overflow.");
		return false;
	}

	// Initialize next call frame on the stack
	CallFrame* frame 	= &vm.frames[vm.frameCount++];
	frame->closure	 	= closure;
	frame->ip			= closure->function->chunk.code;
	// Align with arguments on the stack
	frame->slots		= vm.stackTop - argCount - 1;
	return true;
}

// Handle call to value
static bool callValue(Value callee, size_t argCount) {
	if (IS_OBJ(callee)) {
		switch (OBJ_TYPE(callee)) {
			case OBJ_CLOSURE:
				return call(AS_CLOSURE(callee), argCount);
			case OBJ_NATIVE:
				// Interpret native function call
				NativeFn native	= AS_NATIVE(callee);
				Value result	= native(argCount, vm.stackTop - argCount);
				vm.stackTop	   -= argCount + 1;
				push(result);
				return true;
			default:
				// Break for non-callable object type
				break;
		}
	}
	// Report invalid call
	runtimeError("Can only call functions and classes.");
	return false;
}

// Capture a local upvalue
static ObjUpvalue* captureUpvalue(Value* local) {
	ObjUpvalue* createdUpvalue = newUpvalue(local);
	return createdUpvalue;
}

// Determine if a value is falsey
static bool isFalsey(Value value) {
	return IS_NIL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

// Concatenate two values from the stack into a string
static void concatenate() {
	// Pop two values from top of stack as strings
	ObjString* b = AS_STRING(pop());
	ObjString* a = AS_STRING(pop());

	// Get total length of both strings
	size_t length = a->length + b->length;

	// Allocate space for new string
	char* chars = ALLOCATE(char, length + 1);

	// Copy strings into new string
	memcpy(chars, a->chars, a->length);
	memcpy(chars + a->length, b->chars, b->length);

	// Add null terminator
	chars[length] = '\0';

	// Push result back onto stack
	ObjString* result = takeString(chars, length);
	push(OBJ_VAL(result));
}

// Run vm's interpreter
InterpretResult run() {
	// Get topmost call frame
	CallFrame* frame = &vm.frames[vm.frameCount - 1];

// Read byte and increment pointer
#define READ_BYTE() (*frame->ip++)

// Read 2 bytes (16 bit operand)
#define READ_SHORT()		\
	(frame->ip += 2, (uint16_t)((frame->ip[-2] << 8) | frame->ip[-1]))

// Read constant pool address
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_BYTE()])

// Return string from constant pool
#define READ_STRING() AS_STRING(READ_CONSTANT());

// Do a binary operation with mathematical operators and push result to stack
// Do while loop allows scoping without errors from trailing semicolon
#define BINARY_OP(valueType, op) 							\
	do {													\
		if (!IS_NUMBER(peek(0)) || !IS_NUMBER(peek(1))) {	\
			runtimeError("Operands must be numbers.");		\
			return INTERPRET_RUNTIME_ERROR;					\
		}													\
		double b = AS_NUMBER(pop());						\
		double a = AS_NUMBER(pop());						\
		push(valueType(a op b));							\
	} while (false)

#ifdef DEBUG_STACK_TRACE
	// Print stack trace header
	printf("== stack trace ==\n");
#endif

	// Main loop
	// Reads a single bytecode instruction each loop
	for (;;) {

// Print the current state of the stack if in debug build
#ifdef DEBUG_STACK_TRACE
		// Print stack trace
		for (Value* slot = vm.stack; slot < vm.stackTop; slot++) {
			printf("[ ");
			printValue(*slot);
			printf(" ]");
		}
		printf("\n");
#endif

// Disassemble and print current instruction if in debug build
#ifdef DEBUG_TRACE_EXECUTION
		// Disassemble instructions as they run
		disassembleInstruction(&frame->closure->function->chunk,
				(int)(frame->ip - frame->closure->function->chunk.code));
		printf("\n");
#endif

		uint8_t instruction;
		// Read byte & dispatch instruction based on opcode
		switch (instruction = READ_BYTE()) {
			case OP_CONSTANT: {
				// Push value of constant into stack
				Value constant = READ_CONSTANT();
				push(constant);
				break;
			}
			case OP_NIL:
				// Push nil onto the stack
				push(NIL_VAL);
				break;
			case OP_TRUE:
				// Push true onto the stack
				push(BOOL_VAL(true));
				break;
			case OP_FALSE:
				// Push false onto the stack
				push(BOOL_VAL(false));
				break;
			case OP_POP:
				// Pop value from top of stack
				pop();
				break;
			case OP_GET_LOCAL: {
				// Get slot of local variable
				uint8_t slot = READ_BYTE();

				// Push value from slot to top of call frame
				push(frame->slots[slot]);
				break;
			}
			case OP_SET_LOCAL: {
				// Set slot for local variable
				uint8_t slot = READ_BYTE();

				// Put value in its slot
				vm.stack[slot] = peek(0);
				break;
			}
			case OP_GET_GLOBAL: {
				// Get identifier name from constant pool
				ObjString* name = READ_STRING();

				// Initialize variable to store global's value
				Value value;

				// Try to get global's value
				if (!tableGet(&vm.globals, name, &value)) {
					// Report error if failed
					runtimeError("Undefined variable '%s'.", name->chars);

					// End interpreter with runtime error
					return INTERPRET_RUNTIME_ERROR;
				}
				
				// Push global's value to the stack
				push(value);
				break;
			}
			case OP_DEFINE_GLOBAL: {
				// Get identifier name from constant pool
				ObjString* name = READ_STRING();

				// Add to globals hash table and pop from stack
				tableSet(&vm.globals, name, peek(0));
				pop();
				break;
			}
			case OP_SET_GLOBAL: {
				// Get identifier name from constant pool
				ObjString* name = READ_STRING();

				// Update value of global if it exists, else runtime error
				if (tableSet(&vm.globals, name, peek(0))) {
					// Delete newly created variable
					tableDelete(&vm.globals, name);
					// Fail with runtime error
					runtimeError("Undefined variable '%s'.", name->chars);
					return INTERPRET_RUNTIME_ERROR;
				}
				break;
			}
			case OP_GET_UPVALUE: {
				uint8_t slot = READ_BYTE();
				// Push upvalue location to the current call frame
				push(*frame->closure->upvalues[slot]->location);
				break;
			}
			case OP_SET_UPVALUE: {
				uint8_t slot = READ_BYTE();
				// Get upvalue location from the stack
				*frame->closure->upvalues[slot]->location = peek(0);
				break;
			}
			case OP_EQUAL: {
				// Pop two values from the stack
				Value a = pop();
				Value b = pop();
				// Check equality and push result
				push(BOOL_VAL(valuesEqual(a, b)));
				break;
			}
			case OP_GREATER:
				// Do a greater than comparison
				BINARY_OP(BOOL_VAL, >);
				break;
			case OP_LESS:
				// Do a less than comparison
				BINARY_OP(BOOL_VAL, <);
				break;
			case OP_ADD:
				// Handle string concatenation
				if (IS_STRING(peek(0)) && IS_STRING(peek(1))) {
					concatenate();
				// Handle numeric addition
				} else if (IS_NUMBER(peek(0)) && IS_NUMBER(peek(1))) {
					// Do an additive binary operation
					double b = AS_NUMBER(pop());
					double a = AS_NUMBER(pop());
					push(NUMBER_VAL(a + b));
				// Other types gives runtime error
				// TODO: Handle other types concatenation
				// TODO: Create a macro that can concatenate any data type into a string
				} else {
					runtimeError("Operands must be two numbers or two strings.");
					return INTERPRET_RUNTIME_ERROR;
				}
				break;
			case OP_SUBTRACT:
				// Do a subtractive binary operation
				BINARY_OP(NUMBER_VAL, -);
				break;
			case OP_MULTIPLY:
				// Do a multiplicative binary operation
				BINARY_OP(NUMBER_VAL, *);
				break;
			case OP_DIVIDE:
				// Do a divisive binary operation
				BINARY_OP(NUMBER_VAL, /);
				break;
			case OP_NOT:
				// Check if value is falsy and push to stack as bool
				push(BOOL_VAL(isFalsey(pop())));
				break;
			case OP_NEGATE: 
				// Check if value is not a number
				if (!IS_NUMBER(peek(0))) {
					runtimeError("Operand must be a number.");
					return INTERPRET_RUNTIME_ERROR;
				}
				// Push negated number value to stack
				push(NUMBER_VAL(-AS_NUMBER(pop())));
				break;
			case OP_PRINT:
				// Pop value from stack and print
				printValue(pop());

				// Print newline at end of value
				printf("\n");
				break;
			case OP_JUMP: {
				// Get offset to jump to
				uint16_t offset = READ_SHORT();

				// Move instruction pointer
				frame->ip += offset;
				break;
		  	}
			case OP_JUMP_IF_FALSE: {
				// Get offset to jump to
				uint16_t offset = READ_SHORT();

				// Move instruction pointer
				if (isFalsey(peek(0))) frame->ip += offset;
				break;
			}
			case OP_LOOP: {
				// Get offset to loop back to
				uint16_t offset = READ_SHORT();
				frame->ip -= offset;
				break;
			}
			case OP_CALL: {
				// Get argument count
				size_t argCount = READ_BYTE();

				// Handle failed call
				if (!callValue(peek(argCount), argCount)) {
					return INTERPRET_RUNTIME_ERROR;
				}
				// Update frame pointer
				frame = &vm.frames[vm.frameCount - 1];
				break;
			}
			case OP_CLOSURE: {
				// Get function from constants pool
				ObjFunction* function = AS_FUNCTION(READ_CONSTANT());

				// Wrap closure around it
				ObjClosure* closure	= newClosure(function);

				// Push closure to stack
				push(OBJ_VAL(closure));

				// Walk through OP_CLOSURE operands to get upvalues
				for (size_t i = 0; i < closure->upvalueCount; i++) {
					uint8_t isLocal = READ_BYTE();
					uint8_t index	= READ_BYTE();

					// Capture local upvalue or get it from call frame
					if (isLocal) {
						closure->upvalues[i] = captureUpvalue(frame->slots + index);
					} else {
						closure->upvalues[i] = frame->closure->upvalues[index];
					}
				}

				break;
			}
			case OP_RETURN:
#ifdef DEBUG_STACK_TRACE
				// Print stack trace end
				printf("\n");
#endif
				// Pop passed result
				Value result = pop();

				// Remove call frame
				vm.frameCount--;

				// If at top-level, end program
				if (vm.frameCount == 0) {
					pop();
					return INTERPRET_OK;
				}

				// Update stack pointer
				vm.stackTop = frame->slots;

				// Push result to stack
				push(result);

				// Go to next frame
				frame = &vm.frames[vm.frameCount - 1];

				break;
		}
	}

// Undefine macros
#undef READ_BYTE
#undef READ_SHORT
#undef READ_CONSTANT
#undef READ_STRING
#undef BINARY_OP
}

// Interpret and load source code into vm's compiler
InterpretResult interpret(const char* source) {
	// Get top-level implicit function
	ObjFunction* function = compile(source);
	if (function == NULL) return INTERPRET_COMPILE_ERROR;

	// Push function to stack
	push(OBJ_VAL(function));

	// Wrap top-level implicit function in a closure for vm
	ObjClosure* closure = newClosure(function);
	pop();
	push(OBJ_VAL(closure));

	// Execute top-level implicit function
	call(closure, 0);

	// Run virtual machine
	return run();
}


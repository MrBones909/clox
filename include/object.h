/**
 * Heap allocated data object
 */

#ifndef CLOX_OBJECT_H
#define CLOX_OBJECT_H

#include "common.h"
#include "chunk.h"
#include "value.h"

/**
 * Macro to extract an object type from a Value
 */
#define OBJ_TYPE(value)		(AS_OBJ(value)->type)

/**
 * Macro to check if object is a function
 */
#define IS_FUNCTION(value)	isObjType(value, OBJ_FUNCTION)

/**
 * Macro to check if object is a native function
 */
#define IS_NATIVE(value)	isObjType(value, OBJ_NATIVE)

/**
 * Macro to check if object is a closure
 */
#define IS_CLOSURE(value)	isObjType(value, OBJ_CLOSURE)

/**
 * Macro to check if object is a string
 */
#define IS_STRING(value)	isObjType(value, OBJ_STRING)

/**
 * Macro to return ObjFunction pointer from Value
 */
#define AS_FUNCTION(value)	((ObjFunction*)AS_OBJ(value))

/**
 * Macro to return ObjNative pointer from Value
 */
#define AS_NATIVE(value)	(((ObjNative*)AS_OBJ(value))->function)

/**
 * Macro to return ObjClosure pointer from Value
 */
#define AS_CLOSURE(value)	((ObjClosure*)AS_OBJ(value))

/**
 * Macro to return ObjString pointer from Value
 */
#define AS_STRING(value)	((ObjString*)AS_OBJ(value))

/**
 * Macro to return a character array from a Value
 */
#define AS_CSTRING(value)	(((ObjString*)AS_OBJ(value))->chars)

/**
 * Valid heap allocated data types
 */
typedef enum {
	OBJ_FUNCTION,
	OBJ_NATIVE,
	OBJ_CLOSURE,
	OBJ_STRING,
	OBJ_UPVALUE,
} ObjType;

/**
 * Heap allocated object struct
 * Acts as a node in a linked list that tracks all heap allocated objects
 */
struct Obj {
	ObjType type;
	struct Obj* next;
};

/**
 * Function type heap allocated data object
 */
typedef struct {
	Obj obj;
	// Number of expected parameters
	int arity;
	// Count captured variables from surrounding scope
	size_t upvalueCount;
	// Function body
	Chunk chunk;
	// Function name
	ObjString* name;
} ObjFunction;

/**
 * Pointer to C implementation of native function
 */
typedef Value (*NativeFn)(size_t argCount, Value* args);

/**
 * Native function heap allocated object
 * Contains object header and pointer to native function implementation
 */
typedef struct {
	Obj obj;
	NativeFn function;
} ObjNative;

/**
 * String type heap allocated data object
 */
struct ObjString {
	Obj obj;
	size_t length;
	char* chars;
	// Hash code
	uint32_t hash;
};

/**
 * Upvalue type heap allocated runtime object
 */
typedef struct ObjUpvalue {
	Obj obj;
	Value* location;
} ObjUpvalue;

/**
 * Closure object to capture local variables at function declaration
 */
typedef struct {
	Obj obj;
	ObjFunction* function;
	ObjUpvalue** upvalues;
	size_t 		 upvalueCount;
} ObjClosure;

/**
 * Create a new zero-initialized function object
 */
ObjFunction* newFunction();

/**
 * Wrap a native C function pointer in a new native function object
 */
ObjNative* newNative(NativeFn function);

/**
 * Wrap a function object in a closure object with captured local variables
 */
ObjClosure* newClosure(ObjFunction* function);

/**
 * Produce a string object from a char array
 * Claims ownership of the already allocated string
 */
ObjString* takeString(char* chars, size_t length);

/**
 * Copy a string's characters directly from lexeme into a Lox string
 */
ObjString* copyString(const char* chars, size_t length);

/**
 * Wraps upvalue object around existing variable address
 */
ObjUpvalue* newUpvalue(Value* slot);

/**
 * Print a heap allocated object's value
 */
void printObject(Value value);

// Check data type of an object
static inline bool isObjType(Value value, ObjType type) {
	return IS_OBJ(value) && AS_OBJ(value)->type == type;
}

#endif

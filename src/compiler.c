/**
 * Compiler implementations
 */

#include <string.h>

#include "common.h"
#include "compiler.h"
#include "scanner.h"

// Conditional debug library
#ifdef DEBUG_PRINT_CODE
#include "debug.h"
#endif

// Parser data structure
typedef struct {
	// Store two tokens
	Token current;
	Token previous;
	// Flag errors
	bool hadError;
	// Prevent error cascades
	bool panicMode;
} Parser;

// Order of precedence
typedef enum {
	PREC_NONE,
	PREC_ASSIGNMENT,
	PREC_OR,
	PREC_AND,
	PREC_EQUALITY,
	PREC_COMPARISON,
	PREC_TERM,
	PREC_FACTOR,
	PREC_UNARY,
	PREC_CALL,
	PREC_PRIMARY
} Precedence;

// Function pointer for ParseFn
typedef void (*ParseFn)(bool canAssign);

// Rule from a row in the parsing table
typedef struct {
	ParseFn prefix;
	ParseFn infix;
	Precedence precedence;
} ParseRule;

// Local variable struct for tracking scopes
typedef struct {
	Token name;
	int depth;
} Local;

// Upvalue struct for tracking enclosing scoped variables used by functions
typedef struct {
	uint8_t index;
	bool isLocal;
} Upvalue;

// Enum for tracking whether function is top-level or user defined
typedef enum {
	TYPE_FUNCTION,
	TYPE_SCRIPT
} FunctionType;

// Compiler struct for tracking state
typedef struct Compiler {
	// Pointer to compiler enclosing this one
	struct Compiler* enclosing;
	
	// Current function
	ObjFunction* function;
	FunctionType type;
	
	// Local variable tracking
	Local locals[UINT8_COUNT];
	size_t localCount;
	Upvalue upvalues[UINT8_COUNT];
	int scopeDepth;
} Compiler;

// Forward declarations
static void expression();
static void statement();
static void declaration();
static ParseRule* getRule(TokenType type);

// Global parser
Parser parser;

// Global pointer for tracking current compiler state
Compiler* current = NULL;

// Return current bytecode chunk
static Chunk* currentChunk() {
	// Current chunk is always owned by current function
	return &current->function->chunk;
}

// Handle error messaging and flag
static void errorAt(Token* token, const char* message) {
	// Enter panic mode to prevent error cascade
	if (parser.panicMode) return;
	parser.panicMode = true;
	// Print first part of error message
	fprintf(stderr, "[line %zu] Error", token->line);

	// Print error location
	if (token->type == TOKEN_EOF) {
		fprintf(stderr, " at end");
	} else if (token->type == TOKEN_ERROR) {
		// Nothing
	} else {
		fprintf(stderr, " at '%.*s'", (int)token->length, token->start);
	}

	// Print error message
	fprintf(stderr, ": %s\n", message);

	// Flag error
	parser.hadError = true;
}

// Report error
static void error(const char* message) {
	errorAt(&parser.previous, message);
}

// Handle error at current token
static void errorAtCurrent(const char* message) {
	errorAt(&parser.current, message);
}

// Advance to next token and store previous
static void advance() {
	// Store current in previous
	parser.previous = parser.current;

	// Get next token
	for (;;) {
		parser.current = scanToken();
		if (parser.current.type != TOKEN_ERROR) break;

		// Handle error token
		errorAtCurrent(parser.current.start);
	}
}

// Consume token if it matches argument, otherwise give error
static void consume(TokenType type, const char* message) {
	if (parser.current.type == type) {
		advance();
		return;
	}

	errorAtCurrent(message);
}

// Check if token type matches
static bool check(TokenType type) {
	return parser.current.type == type;
}

// Advance if token type matches
static bool match(TokenType type) {
	// Stop if token type doesn't match
	if (!check(type)) return false;
	// Advance if it does
	advance();
	return true;
}

// Append a compiled byte to a chunk
static void emitByte(uint8_t byte) {
	writeChunk(currentChunk(), byte, parser.previous.line);
}

// Append two bytes to a chunk
static void emitBytes(uint8_t byte1, uint8_t byte2) {
	emitByte(byte1);
	emitByte(byte2);
}

// Append a loop instruction to a chunk
static void emitLoop(size_t loopStart) {
	// Emit loop code
	emitByte(OP_LOOP);

	// Calculate offset of loop start
	size_t offset = currentChunk()->count - loopStart + 2;
	if (offset > UINT16_MAX) error("Loop body too large.");

	// Emit offsets for jump to beginning of loop
	emitByte(((int)offset >> 8) & 0xff);
	emitByte((int)offset & 0xff);
}

// Append a jump instruction to a chunk
static int emitJump(uint8_t instruction) {
	// Emit specified jump instruction
	emitByte(instruction);
	
	// Placeholder offset
	emitByte(0xff);
	emitByte(0xff);

	// Don't count offset as separate instruction
	return currentChunk()->count - 2;
}

// Append a return code to a chunk
static void emitReturn() {
	// Implicitly return nil
	emitByte(OP_NIL);
	emitByte(OP_RETURN);
}

// Handle constant value
static uint8_t makeConstant(Value value) {
	// Add value to constant pool and retrieve its index
	size_t constant = addConstant(currentChunk(), value);

	// Ensure index can be converted to 8-bit integer
	if (constant > UINT8_MAX) {
		error("Too many constants in one chunk.");
		return 0;
	}

	// Return index as 8-bit integer
	return (uint8_t)constant;
}

// Append a constant code and operand to a chunk
static void emitConstant(Value value) {
	emitBytes(OP_CONSTANT, makeConstant(value));
}

// Patch jump instruction with correct offset
static void patchJump(int offset) {
	// Go back 2 offsets to beginning of jump offset
	int jump = currentChunk()->count - offset - 2;

	// Ensure less than max possible offset
	if (jump > UINT16_MAX) {
		error("Too much code to jump over.");
	}

	// Patch offset with bitwise operations
	currentChunk()->code[offset] = (jump >> 8) & 0xff;
	currentChunk()->code[offset + 1] = jump & 0xff;
}

// Initialize compiler
static void initCompiler(Compiler* compiler, FunctionType type) {
	// Remember enclosing compiler
	compiler->enclosing = current;

	// Create function of given type
	compiler->function 	= NULL;
	compiler->type		= type;

	// Initialize fields
	compiler->localCount = 0;
	compiler->scopeDepth = 0;

	// Initialize function
	compiler->function = newFunction();

	// Point global pointer at it
	current = compiler;

	// Store function name
	if (type != TYPE_SCRIPT) {
		current->function->name = copyString(parser.previous.start, parser.previous.length);
	}

	// Compiler claims stack slot 0 for function
	Local* local = &current->locals[current->localCount++];
	local->depth 		= 0;
	local->name.start 	= "";
	local->name.length	= 0;
}

// Emit return code at end of function and return current function
static ObjFunction* endCompiler() {
	emitReturn();

	// Get current function
	ObjFunction* function = current->function;

// Dump chunk of bytecode to terminal for debugging
#ifdef DEBUG_PRINT_CODE
	if (!parser.hadError) {
		// Takes user-defined function name or sets name to <script> if NULL
		disassembleChunk(currentChunk(), function->name != NULL ? function->name->chars : "<script>");
	}
#endif

	// Return global pointer to enclosing compiler
	current = current->enclosing;

	// Return function object
	return function;
}

// Start a new scope
static void beginScope() {
	current->scopeDepth++;
}

// End a scope
static void endScope() {
	current->scopeDepth--;

	// Remove all local variables from ended scope
	while (current->localCount > 0 &&
		   // Free space by decrementing array count
		   current->locals[current->localCount - 1].depth >
		   current->scopeDepth) {
		// Pop local from the stack
		emitByte(OP_POP);
		// Decrement count
		current->localCount--;
	}
}

// Ensure proper parsing precedence
static void parsePrecedence(Precedence precedence) {
	// Consume next token
	advance();

	// Look up the token's parse rule
	ParseFn prefixRule = getRule(parser.previous.type)->prefix;

	// If rule is null report syntax error
	if (prefixRule == NULL) {
		error("Expect expression.");
		return;
	}

	// Ensure assignment only occurs at low enough precedence
	bool canAssign = precedence <= PREC_ASSIGNMENT;
	prefixRule(canAssign);

	// Handle infix expression
	while (precedence <= getRule(parser.current.type)->precedence) {
		// Consume next token
		advance();
		
		// Handle precedence
		ParseFn infixRule = getRule(parser.previous.type)->infix;
		infixRule(canAssign);
	}

	// Report invalid assignment
	if (canAssign && match(TOKEN_EQUAL)) {
		error("Invalid assignment target.");
	}
}

// Add identifier to constant pool and return its index
static uint8_t identifierConstant(Token* name) {
	return makeConstant(OBJ_VAL(copyString(name->start, name->length)));
}

// Check if two identifiers are the same
static bool identifiersEqual(Token* a, Token* b) {
	// Can't be same if different lengths
	if (a->length != b->length) return false;

	// Compare only if lengths are the same
	return memcmp(a->start, b->start, a->length) == 0;
}

// Resolve a local variable
static int resolveLocal(Compiler* compiler, Token* name) {
	// Iterate through locals in scope backwards to ensure proper shadowing
	for (int i = compiler->localCount - 1; i >= 0; i--) {
		// Get local from array
		Local* local = &compiler->locals[i];

		// Return index of local variable, matches slot in stack
		if (identifiersEqual(name, &local->name)) {
			// Check if variable is initialized and ready for use
			if (local->depth == -1)
				error("Can't read local variable in its own initializer.");

			return i;
		}
	}

	// Signal that variable isn't local
	return -1;
}

// Add upvalue to compiler's list
static int addUpvalue(Compiler* compiler, uint16_t index, bool isLocal) {
	// Count upvalues in function
	size_t upvalueCount = compiler->function->upvalueCount;

	// Check if function already has an upvalue for this variable
	for (size_t i = 0; i < upvalueCount; i++) {
		Upvalue* upvalue = &compiler->upvalues[i];
		if (upvalue->index == index && upvalue->isLocal == isLocal) {
			return (int)i;
		}
	}

	// Prevent overflowing compiler upvalue list
	if (upvalueCount == UINT8_COUNT) {
		error("Too many closure variables in function.");
		return 0;
	}

	// Add to list
	compiler->upvalues[upvalueCount].isLocal = isLocal;
	compiler->upvalues[upvalueCount].index	 = index;
	return compiler->function->upvalueCount++;
}

// Resolve local variable in enclosing scopes
static int resolveUpvalue(Compiler* compiler, Token* name) {
	// Check for enclosing scope
	if (compiler->enclosing == NULL) return -1;

	// Get local variable from enclosing scope
	int local = resolveLocal(compiler->enclosing, name);
	if (local != -1) {
		return addUpvalue(compiler, (uint16_t)local, true);
	}

	// Recursively travel through enclosing scopes until local variable or top level scope is found
	int upvalue = resolveUpvalue(compiler->enclosing, name);
	if (upvalue != -1) {
		return addUpvalue(compiler, (uint8_t)upvalue, false);
	}

	return -1;
}

// Add local variable to list
static void addLocal(Token name) {
	// Max amount of locals per chunk reached
	if (current->localCount == UINT8_COUNT) {
		error("Too many local variables in function.");
		return;
	}

	// Add to local variable list and increment count
	Local* local = &current->locals[current->localCount++];

	// Store local variable state
	local->name  = name;
	// Sentinel value denotes uninitialized variable
	local->depth = -1;
}

// Declare existance of local variable
static void declareVariable() {
	// Ignore global variables
	if (current->scopeDepth == 0) return;

	// Get identifier of local variable
	Token* name = &parser.previous;

	// Iterate through locals to ensure no redeclaring has occurred
	for (int i = current->localCount - 1; i >= 0; i--) {
		Local* local = &current->locals[i];

		// Its fine to declare variables with same name in different scopes
		if (local->depth != -1 && local->depth < current->scopeDepth) {
			break;
		}
		
		// Report error for redeclaring local variable
		if (identifiersEqual(name, &local->name))
			error("Already a variable with this name in this scope.");
	}

	// Add to list tracking local variables
	addLocal(*name);
}

// Try to parse variable name, report error if it failes
static uint8_t parseVariable(const char* errorMessage) {
	// Check for identifier
	consume(TOKEN_IDENT, errorMessage);

	// Handled by this function if its a local variable
	declareVariable();
	// Since locals aren't looked up by name, index doesn't matter
	// Local variables live on the stack
	if (current->scopeDepth > 0) return 0;

	// Make an identifier constant and return its index
	return identifierConstant(&parser.previous);
}

// Mark a variable as initialized by setting correct depth
static void markInitialized() {
	// Functions skip this
	if (current->scopeDepth == 0) return;
	// Set last local's scope depth
	current->locals[current->localCount - 1].depth =
		current->scopeDepth;
}

// Define global variable on the stack
static void defineVariable(uint8_t global) {
	// Ignore local variables
	if (current->scopeDepth > 0) {
		// Mark variable as initialized
		markInitialized();

		return;
	}

	// Compile global declaration
	emitBytes(OP_DEFINE_GLOBAL, global);
}

// Compile and count arguments
static uint8_t argumentList() {
	// Keep count of arguments
	uint8_t argCount = 0;
	
	// If not at end of argument list
	if (!check(TOKEN_RIGHT_PAREN)) {
		// Parse comma-separated arguments as expressions
		do {
			expression();
			// Ensure we don't pass argument limit
			if (argCount == 255) error("Can't have more than 255 arguments.");
			// Count argument
			argCount++;
		} while (match(TOKEN_COMMA));
	}

	// Handle end of arguments
	consume(TOKEN_RIGHT_PAREN, "Expect ')' after arguments.");

	// Return count to caller
	return argCount;
}

// Parse and operator
static void and_(bool canAssign) {
	// Start jump instruction
	int endJump = emitJump(OP_JUMP_IF_FALSE);

	// Pop discarded branch
	emitByte(OP_POP);

	// Parse logical operator precedence
	parsePrecedence(PREC_AND);

	// Patch jump to correct offset
	patchJump(endJump);
}

// Handle expression
static void expression() {
	parsePrecedence(PREC_ASSIGNMENT);
}

// Handle code inside a block
static void block() {
	// Parse code until end of block or end of file
	while (!check(TOKEN_RIGHT_BRACE) && !check(TOKEN_EOF)) {
		declaration();
	}

	// Consume end of block
	consume(TOKEN_RIGHT_BRACE, "Expect '}' after block.");
}

// Handle function body
static void function(FunctionType type) {
	// Initialize a new compiler for function
	Compiler compiler;
	initCompiler(&compiler, type);
	
	// Start function scope
	beginScope();

	// Handle function header
	consume(TOKEN_LEFT_PAREN, 	"Expect '(' after function name.");
	if (!check(TOKEN_RIGHT_PAREN)) {
		// Parse comma-separated function parameters
		do {
			// Increment arity for each parameter
			current->function->arity++;

			// Handle too many parameters
			if (current->function->arity > 255) {
				errorAtCurrent("Can't have more than 255 parameters.");
			}
			// Parse each parameter as variables
			uint8_t constant = parseVariable("Expect parameter name.");
			defineVariable(constant);
		} while (match(TOKEN_COMMA));
	}
	consume(TOKEN_RIGHT_PAREN, 	"Expect ')' after parameters.");
	consume(TOKEN_LEFT_BRACE, 	"Expect '{' before function body.");

	// Compile function body
	block();

	// Store function name as constant
	ObjFunction* function = endCompiler();
	emitBytes(OP_CLOSURE, makeConstant(OBJ_VAL(function)));

	// Capture variables in closure
	for (size_t i = 0; i < function->upvalueCount; i++) {
		// Emite bytecode for upvalues
		emitByte(compiler.upvalues[i].isLocal ? 1 : 0);
		emitByte(compiler.upvalues[i].index);
	}
}

// Handle function declaration
static void funDeclaration() {
	// Parse and store function name
	uint8_t global = parseVariable("Expect function name.");

	// Allow functions to call themselves
	// Initializes function name before body is processed
	markInitialized();

	// Process function body based on type
	function(TYPE_FUNCTION);

	// Define function as a global variable
	defineVariable(global);
}

// Handle variable declaration
static void varDeclaration() {
	// Parse and store global variable
	uint8_t global = parseVariable("Expect variable name.");

	// Parse expression and store result
	if (match(TOKEN_EQUAL)) {
		expression();
	// Set as nil if no initializer
	} else {
		emitByte(OP_NIL);
	}

	// Check for semicolon
	consume(TOKEN_SEMICOLON, "Expect ';' after variable declaration.");

	// Create the global variable on the stack
	defineVariable(global);
}

// Handle expression statement
static void expressionStatement() {
	// Parse expression
	expression();

	// Find end of line
	consume(TOKEN_SEMICOLON, "Expect ';' after value.");

	// Instruction to pop value from the stack
	emitByte(OP_POP);
}

// Handle for loop
static void forStatement() {
	// Create for loop scope
	beginScope();

	// Find opening parenthesis
	consume(TOKEN_LEFT_PAREN, "Expect '(' after 'for'.");

	// Handle initializer clause
	if (match(TOKEN_SEMICOLON)) {
		// No initializer - pass
	} else if (match(TOKEN_VAR)) {
		// Handle variable declaration
		varDeclaration();
	} else {
		// Handle expression
		expressionStatement();
	}

	// Record loop start offset
	size_t loopStart = currentChunk()->count;

	// Initialize exitJump with empty signal
	int exitJump = -1;

	// Handle condition clause
	if (!match(TOKEN_SEMICOLON)) {
		// If there is a condition expression, parse it
		expression();

		// Find second semicolon
		consume(TOKEN_SEMICOLON, "Expect ';' after loop condition.");

		// Jump out of loop if condition is false
		exitJump = emitJump(OP_JUMP_IF_FALSE);
		emitByte(OP_POP); // Pop condition
	}

	// Handle increment clause
	if (!match(TOKEN_RIGHT_PAREN)) {
		// Jump past increment into loop body
		int bodyJump = emitJump(OP_JUMP);

		// Get offset for increment bytecode
		size_t incrementStart = currentChunk()->count;

		// Handle increment expression and discard its value
		expression();
		emitByte(OP_POP);

		// Find closing parenthesis
		consume(TOKEN_RIGHT_PAREN, "Expect ')' after for clause.");

		// Start first loop
		emitLoop(loopStart);

		// Set start to increment for each successive loop
		loopStart = incrementStart;

		// Patch jump to properly jump past increment
		patchJump(bodyJump);
	}

	// Handle looping code
	statement();

	// Emit bytecode
	emitLoop(loopStart);

	// Patch jump to ensure it leaves loop
	if (exitJump != -1 ) {
		patchJump(exitJump);
		emitByte(OP_POP);
	}

	endScope();
}

// Handle branching based on value at top of stack
static void ifStatement() {
	// Handle parentheses and condition
	consume(TOKEN_LEFT_PAREN, "Expect '(' after 'if'.");
	expression();
	consume(TOKEN_RIGHT_PAREN, "Expect ')' after condition.");

	// Create jump instruction with placeholder offset
	int thenJump = emitJump(OP_JUMP_IF_FALSE);

	// Discard condition
	emitByte(OP_POP);

	// Parse statement
	statement();

	// Skip else branch if truthy
	int elseJump = emitJump(OP_JUMP);

	// Patch jump instruction with actual offset to jump to
	patchJump(thenJump);

	// Discard condition
	emitByte(OP_POP);

	// Parse else branch
	if (match(TOKEN_ELSE)) statement();

	// Path else jump instruction
	patchJump(elseJump);
}

// Handle print statement
static void printStatement() {
	// Parse expression
	expression();
	
	// Find end of line
	consume(TOKEN_SEMICOLON, "Expect ';' after value.");

	// Instruction to print result of expression
	emitByte(OP_PRINT);
}

// Handle return statement
static void returnStatement() {
	// Fail if used outside of a function
	if (current->type == TYPE_SCRIPT) error("Can't return from top-level code.");

	if (match(TOKEN_SEMICOLON)) {
		// Return nil
		emitReturn();
	} else {
		// Parse returned expression
		expression();
		consume(TOKEN_SEMICOLON, "Expect ';' after return value.");
		emitByte(OP_RETURN);
	}
}

// Handle while statement
static void whileStatement() {
	// Remember start point of loop
	size_t loopStart = currentChunk()->count;

	// Find left parenthesis
	consume(TOKEN_LEFT_PAREN, "Expect '(' after 'while'.");

	// Parse expression
	expression();

	// Find right parenthesis
	consume(TOKEN_RIGHT_PAREN, "Expect ')' after condition.");

	// Jump out of loop if condition false
	int exitJump = emitJump(OP_JUMP_IF_FALSE);
	emitByte(OP_POP);

	// Parse statement
	statement();

	// Handle loop
	emitLoop(loopStart);

	// Patch jump with condition from statement
	patchJump(exitJump);
	emitByte(OP_POP);
}

// Handle error synchronization
// Ignores tokens until a statement boundary is found
static void synchronize() {
	// Reset panic mode flag
	parser.panicMode = false;

	// Consume until statement boundary
	while (parser.current.type != EOF) {
		// Stop at end of line
		if (parser.previous.type == TOKEN_SEMICOLON) return;

		// Stop at next statement
		switch (parser.current.type) {
			case TOKEN_CLASS:
			case TOKEN_FUN:
			case TOKEN_VAR:
			case TOKEN_FOR:
			case TOKEN_IF:
			case TOKEN_WHILE:
			case TOKEN_PRINT:
			case TOKEN_RETURN:
				return;

			default:
				/* Nothing */;
		}

		// Advance without parsing
		advance();
	}
}

// Handle declarations
static void declaration() {
	// If function declaration forward to funDeclaration()
	if (match(TOKEN_FUN)) {
		funDeclaration();
	// If variable declaration forward to varDeclaration()
	} else if (match(TOKEN_VAR)) {
		varDeclaration();
	// If not a declaration forward to statement()
	} else {
		statement();
	}

	// Start error synchronization
	if (parser.panicMode) synchronize();
}

// Handle statements
static void statement() {
	// Handle print statement
	if (match(TOKEN_PRINT)) {
		printStatement();
	// Handle for statement
	} else if (match(TOKEN_FOR)) {
		forStatement();
	// Handle if statement
	} else if (match(TOKEN_IF)) {
		ifStatement();
	// Handle return statement
	} else if (match(TOKEN_RETURN)) {
		returnStatement();
	// Handle while statement
	} else if (match(TOKEN_WHILE)) {
		whileStatement();
	// Handle block statement
	} else if (match(TOKEN_LEFT_BRACE)) {
		beginScope(); 	// {
		block();		//	code;
		endScope();		// }
	// Handle expression statement
	} else {
		expressionStatement();
	}
}

// Handle parenthesized groupings
static void grouping(bool canAssign) {
	// Handle grouped expression
	expression();

	// Look for closing parenthesis
	consume(TOKEN_RIGHT_PAREN, "Expect ')' after expression.");
}

// Handle number token
static void number(bool canAssign) {
	// Convert string to double
	double value = strtod(parser.previous.start, NULL);

	// Push to runtime stack with constant opcode
	emitConstant(NUMBER_VAL(value));
}

// Parse or operator
static void or_(bool canAssign) {
	// Jump to pop instruction if falsey
	int elseJump = emitJump(OP_JUMP_IF_FALSE);

	// Jump to end
	int endJump = emitJump(OP_JUMP);

	// Patch elseJump to go right before pop instruction
	patchJump(elseJump);

	// Pop value from stack
	emitByte(OP_POP);

	// Parse or statement with precedence
	parsePrecedence(PREC_OR);

	// Patch endJump to jump to end
	patchJump(endJump);
}

// Handle string token
static void string(bool canAssign) {
	emitConstant(OBJ_VAL(copyString(parser.previous.start + 1, parser.previous.length - 2)));
}

// Load variable
static void namedVariable(Token name, bool canAssign) {
	// Variable getter and setter instructions
	uint8_t getOp, setOp;

	// Resolve local variable
	int arg = resolveLocal(current, &name);

	// Check if local
	if (arg != -1) {
		// Use local variable instructions
		getOp = OP_GET_LOCAL;
		setOp = OP_SET_LOCAL;
	// Resolve local variable in surrounding scopes
	} else if ((arg = resolveUpvalue(current, &name)) != -1) {
		// Use upvalue instructions
		getOp = OP_GET_UPVALUE;
		setOp = OP_SET_UPVALUE;
	// Else define global
	} else {
		// Use global variable functions
		arg = identifierConstant(&name);
		// Use global variable instructions
		getOp = OP_GET_GLOBAL;
		setOp = OP_SET_GLOBAL;
	}

	// Set variable if assignment
	if (canAssign && match(TOKEN_EQUAL)) {
		// Parse expression
		expression();
		// Store result in variable
		emitBytes(setOp, (uint8_t)arg);
	// Else get variable
	} else {
		// Get value from variable
		emitBytes(getOp, (uint8_t)arg);
	}
}

// Handle variables
static void variable(bool canAssign) {
	namedVariable(parser.previous, canAssign);
}

// Handle binary expression
static void binary(bool canAssign) {
	// Get operator from previous token
	TokenType operatorType = parser.previous.type;

	// Get parsing rule
	ParseRule* rule = getRule(operatorType);

	// Get precedence
	parsePrecedence((Precedence)(rule->precedence + 1));

	// Handle operation
	switch (operatorType) {
		case TOKEN_BANG_EQUAL:		emitBytes(OP_EQUAL, OP_NOT);	break;
		case TOKEN_EQUAL_EQUAL:		emitByte(OP_EQUAL);				break;
		case TOKEN_GREATER:			emitByte(OP_GREATER);			break;
		case TOKEN_GREATER_EQUAL:	emitBytes(OP_LESS, OP_NOT);		break;
		case TOKEN_LESS:			emitByte(OP_LESS);				break;
		case TOKEN_LESS_EQUAL:		emitBytes(OP_GREATER, OP_NOT);	break;
		case TOKEN_PLUS:			emitByte(OP_ADD);				break;
		case TOKEN_MINUS:			emitByte(OP_SUBTRACT);			break;
		case TOKEN_STAR:			emitByte(OP_MULTIPLY);			break;
		case TOKEN_SLASH:			emitByte(OP_DIVIDE);			break;

		default: return;
	}
}

// Handle function call expression
static void call(bool canAssign) {
	uint8_t argCount = argumentList();
	emitBytes(OP_CALL, argCount);
}

// Handle literals with dedicated opcodes
static void literal(bool canAssign) {
	switch (parser.previous.type) {
		case TOKEN_FALSE: 	emitByte(OP_FALSE);	break;
		case TOKEN_NIL:		emitByte(OP_NIL);	break;
		case TOKEN_TRUE:	emitByte(OP_TRUE);	break;
		default: return;
	}
}

// Handle unary expression
static void unary(bool canAssign) {
	// Get operator from previous token
	TokenType operatorType = parser.previous.type;

	// Compile the operand
	parsePrecedence(PREC_UNARY);

	// Emit operator instruction
	switch (operatorType) {
		case TOKEN_BANG:	emitByte(OP_NOT);	 break;
		case TOKEN_MINUS: 	emitByte(OP_NEGATE); break;
		default: return;
	}
}

// Array of ParseRules, the parser table
// Uses designated initializer syntax to avoid having to count indexes
ParseRule rules[] = {
    [TOKEN_LEFT_PAREN]    = {grouping,  call,	  PREC_CALL},
    [TOKEN_RIGHT_PAREN]   = {NULL, 		NULL,	  PREC_NONE},
    [TOKEN_LEFT_BRACE]    = {NULL, 		NULL,	  PREC_NONE},
    [TOKEN_RIGHT_BRACE]   = {NULL, 		NULL,	  PREC_NONE},
    [TOKEN_COMMA]         = {NULL, 		NULL,	  PREC_NONE},
    [TOKEN_DOT]           = {NULL, 		NULL,	  PREC_NONE},
    [TOKEN_MINUS]         = {unary,		binary,   PREC_TERM},
    [TOKEN_PLUS]          = {NULL, 		binary,   PREC_TERM},
    [TOKEN_SEMICOLON]     = {NULL, 		NULL, 	  PREC_NONE},
    [TOKEN_SLASH]         = {NULL, 		binary,   PREC_FACTOR},
    [TOKEN_STAR]          = {NULL, 		binary,   PREC_FACTOR},
    [TOKEN_BANG]          = {unary,		NULL, 	  PREC_NONE},
    [TOKEN_BANG_EQUAL]    = {NULL, 		binary,   PREC_EQUALITY},
    [TOKEN_EQUAL]         = {NULL, 		NULL, 	  PREC_NONE},
    [TOKEN_EQUAL_EQUAL]   = {NULL, 		binary,	  PREC_EQUALITY},
    [TOKEN_GREATER]       = {NULL, 		binary,	  PREC_COMPARISON},
    [TOKEN_GREATER_EQUAL] = {NULL, 		binary,	  PREC_COMPARISON},
    [TOKEN_LESS]          = {NULL, 		binary,	  PREC_COMPARISON},
    [TOKEN_LESS_EQUAL]    = {NULL, 		binary,	  PREC_COMPARISON},
    [TOKEN_IDENT]         = {variable,	NULL,	  PREC_NONE},
    [TOKEN_STRING]        = {string,	NULL,	  PREC_NONE},
    [TOKEN_NUMBER]        = {number, 	NULL,	  PREC_NONE},
    [TOKEN_AND]           = {NULL,		and_,	  PREC_AND},
    [TOKEN_CLASS]         = {NULL,	 	NULL,	  PREC_NONE},
    [TOKEN_ELSE]          = {NULL,	 	NULL,	  PREC_NONE},
    [TOKEN_FALSE]         = {literal,	NULL,	  PREC_NONE},
    [TOKEN_FOR]           = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_FUN]           = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_IF]            = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_NIL]           = {literal,  	NULL,	  PREC_NONE},
    [TOKEN_OR]            = {NULL,	    or_,	  PREC_OR},
    [TOKEN_PRINT]         = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_RETURN]        = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_SUPER]         = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_THIS]          = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_TRUE]          = {literal,  	NULL,	  PREC_NONE},
    [TOKEN_VAR]           = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_WHILE]         = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_ERROR]         = {NULL,	    NULL,	  PREC_NONE},
    [TOKEN_EOF]           = {NULL,	    NULL,	  PREC_NONE},
};

// Get rule from parsing rules table
static ParseRule* getRule(TokenType type) {
	return &rules[type];
}

// Begin compilation of source to bytecode
ObjFunction* compile(const char* source) {
	// Initialize scanner
	initScanner(source);

	// Initialize compiler with script type top-level function
	Compiler compiler;
	initCompiler(&compiler, TYPE_SCRIPT);

	// Initialize parser error handling
	parser.hadError = false;
	parser.panicMode = false;

	// Consume first character
	advance();

	// Parse and compile declarations/statements until end of file
	while (!match(TOKEN_EOF)) {
		declaration();
	}

	// Look for end of file
	consume(TOKEN_EOF, "Expect end of expression.");

	// End program and get pointer to compiled function
	ObjFunction* function = endCompiler();

	// Return pointer to compiled function if no error
	return parser.hadError ? NULL : function;
}

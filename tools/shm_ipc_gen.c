/**
 * @file shm_ipc_gen.c
 * @brief Standalone C99 IDL generator for Linux and Windows build hosts.
 * @details No runtime dependency besides the C library. The generated C99
 * clients and dispatchers use shm_ipc_transport.h, not host OS facilities.
 */
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define MAKE_DIR(path) _mkdir(path)
#else
#define MAKE_DIR(path) mkdir(path, 0777)
#endif

#define NAME_SIZE 128
#define OUTPUT_COUNT 5
#define INPUT_LIMIT (16u * 1024u * 1024u)

typedef struct { void* data; size_t count; size_t capacity; } Vector;
typedef struct { char* data; size_t size; size_t capacity; } Text;
typedef struct { char value[NAME_SIZE]; } Name;
typedef struct { Name name; unsigned width; uint64_t value; } Constant;
typedef struct { Name name; unsigned width; unsigned count; int array; } Type;
typedef struct { Name name; size_t type; int direction; } Param;
typedef struct
{
    Name name;
    size_t interface_index;
    int oneway;
    unsigned result;
    Vector params;
} Function;
typedef struct
{
    Vector constants;
    Vector types;
    Vector functions;
    Vector interfaces;
    Vector names;
    const char* input;
    size_t position;
    size_t line;
    char token[NAME_SIZE];
} Model;

static Model model;

static void fail(const char* format, ...)
{
    va_list args;
    fprintf(stderr, "shm_ipc_gen: ");
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    exit(EXIT_FAILURE);
}

static void* allocate(size_t size)
{
    void* memory = malloc(size);
    if (memory == NULL)
    {
        fail("out of memory");
    }
    return memory;
}

static void* append(Vector* vector, size_t element_size)
{
    void* item;
    if (vector->count == vector->capacity)
    {
        size_t capacity = vector->capacity ? vector->capacity * 2 : 8;
        void* memory;
        if (capacity < vector->capacity || capacity > SIZE_MAX / element_size)
        {
            fail("too many declarations");
        }
        memory = realloc(vector->data, capacity * element_size);
        if (memory == NULL)
        {
            fail("out of memory");
        }
        vector->data = memory;
        vector->capacity = capacity;
    }
    item = (char*)vector->data + vector->count++ * element_size;
    memset(item, 0, element_size);
    return item;
}

static void emit(Text* text, const char* format, ...)
{
    int required;
    va_list args;
    size_t size;
    va_start(args, format);
    required = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (required < 0 || (size_t)required > SIZE_MAX - text->size - 1)
    {
        fail("cannot format generated output");
    }
    size = text->size + (size_t)required + 1;
    if (size > text->capacity)
    {
        size_t capacity = size <= SIZE_MAX / 2 ? size * 2 : size;
        char* memory = (char*)realloc(text->data, capacity);
        if (memory == NULL)
        {
            fail("out of memory");
        }
        text->data = memory;
        text->capacity = capacity;
    }
    va_start(args, format);
    vsnprintf(text->data + text->size, text->capacity - text->size, format, args);
    va_end(args);
    text->size += (size_t)required;
}

static char* read_file(const char* path, size_t* length, int optional)
{
    FILE* file = fopen(path, "rb");
    long end = 0;
    size_t size;
    char* data;
    if (file == NULL)
    {
        if (optional && errno == ENOENT)
        {
            return NULL;
        }
        fail("cannot open %s: %s", path, strerror(errno));
    }
    if (fseek(file, 0, SEEK_END) != 0 || (end = ftell(file)) < 0 || (!optional && (unsigned long)end > INPUT_LIMIT))
    {
        fail("cannot read %s or file exceeds %u bytes", path, INPUT_LIMIT);
    }
    rewind(file);
    size = (size_t)end;
    data = (char*)allocate(size + 1);
    if (fread(data, 1, size, file) != size || ferror(file))
    {
        fail("cannot read %s", path);
    }
    if (fclose(file) != 0)
    {
        fail("cannot close %s", path);
    }
    data[size] = '\0';
    *length = size;
    return data;
}

/* Strict lexer with source line diagnostics and bounded identifiers. */
static void next(void)
{
    const char* input = model.input;
    size_t start;
    size_t size;
    for (;;)
    {
        unsigned char c = (unsigned char)input[model.position];
        if (isspace(c))
        {
            if (c == '\n')
            {
                ++model.line;
            }
            ++model.position;
        }
        else if (c == '/' && input[model.position + 1] == '/')
        {
            while (input[model.position] && input[model.position] != '\n')
            {
                ++model.position;
            }
        }
        else if (c == '/' && input[model.position + 1] == '*')
        {
            model.position += 2;
            while (input[model.position] && !(input[model.position] == '*' && input[model.position + 1] == '/'))
            {
                if (input[model.position++] == '\n')
                {
                    ++model.line;
                }
            }
            if (!input[model.position])
            {
                fail("line %zu: unterminated comment", model.line);
            }
            model.position += 2;
        }
        else
        {
            break;
        }
    }
    start = model.position;
    if (isalpha((unsigned char)input[start]) || input[start] == '_')
    {
        do
        {
            ++model.position;
        } while (isalnum((unsigned char)input[model.position]) || input[model.position] == '_');
    }
    else if (isdigit((unsigned char)input[start]))
    {
        while (isdigit((unsigned char)input[model.position]))
        {
            ++model.position;
        }
    }
    else if (input[start] == '-' && input[start + 1] == '>')
    {
        model.position += 2;
    }
    else if (input[start])
    {
        ++model.position;
    }
    size = model.position - start;
    if (size >= NAME_SIZE)
    {
        fail("line %zu: token too long (maximum %d characters)", model.line, NAME_SIZE - 1);
    }
    memcpy(model.token, input + start, size);
    model.token[size] = '\0';
}

static int is_token(const char* token) { return strcmp(model.token, token) == 0; }

static void take(const char* token)
{
    if (!is_token(token))
    {
        fail("line %zu: expected '%s', got '%s'", model.line, token, model.token);
    }
    next();
}

static Name identifier(int global)
{
    static const char* keywords[] = {
        "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else",
        "enum", "extern", "float", "for", "goto", "if", "inline", "int", "long", "register",
        "restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch", "typedef",
        "union", "unsigned", "void", "volatile", "while", "_Bool", "_Complex", "_Imaginary",
        "alignas", "alignof", "and", "and_eq", "asm", "bitand", "bitor", "bool", "catch",
        "char16_t", "char32_t", "class", "compl", "constexpr", "const_cast", "decltype",
        "delete", "dynamic_cast", "explicit", "export", "false", "friend", "mutable",
        "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq",
        "private", "protected", "public", "reinterpret_cast", "static_assert", "static_cast",
        "template", "this", "thread_local", "throw", "true", "try", "typeid", "typename",
        "using", "virtual", "wchar_t", "xor", "xor_eq",
        "uint8_t", "uint16_t", "uint32_t", "uint64_t", "size_t", "NULL"
    };
    Name name;
    size_t i;
    if (!isalpha((unsigned char)model.token[0]) || strncmp(model.token, "shm_gen_", 8) == 0)
    {
        fail("line %zu: invalid or reserved identifier '%s'", model.line, model.token);
    }
    for (i = 0; i < strlen(model.token); ++i)
    {
        if (!isalnum((unsigned char)model.token[i]) && model.token[i] != '_')
        {
            fail("line %zu: invalid identifier '%s'", model.line, model.token);
        }
    }
    for (i = 0; i < sizeof(keywords) / sizeof(keywords[0]); ++i)
    {
        if (is_token(keywords[i]))
        {
            fail("line %zu: reserved identifier '%s'", model.line, model.token);
        }
    }
    if (strncmp(model.token, "SHM_IPC_", 8) == 0 || strncmp(model.token, "SHM_IDL_", 8) == 0 ||
        strncmp(model.token, "shm_ipc_", 8) == 0 || strncmp(model.token, "shm_idl_", 8) == 0 ||
        strncmp(model.token, "shm_call_", 9) == 0 || strncmp(model.token, "shm_client_", 11) == 0 ||
        strncmp(model.token, "shm_handlers_", 13) == 0 || strncmp(model.token, "shm_server_", 11) == 0 ||
        strncmp(model.token, "shm_dispatch_", 13) == 0)
    {
        fail("line %zu: identifier uses a reserved generated-code prefix '%s'", model.line, model.token);
    }
    strcpy(name.value, model.token);
    if (global)
    {
        Name* names = (Name*)model.names.data;
        for (i = 0; i < model.names.count; ++i)
        {
            if (strcmp(names[i].value, name.value) == 0)
            {
                fail("line %zu: duplicate name '%s'", model.line, name.value);
            }
        }
        *(Name*)append(&model.names, sizeof(Name)) = name;
    }
    next();
    return name;
}

static uint64_t number(void)
{
    uint64_t value = 0;
    size_t i;
    if (!model.token[0])
    {
        fail("line %zu: expected integer", model.line);
    }
    for (i = 0; model.token[i]; ++i)
    {
        unsigned digit = (unsigned)(model.token[i] - '0');
        if (digit > 9 || value > (UINT64_MAX - digit) / 10)
        {
            fail("line %zu: invalid or overflowing integer '%s'", model.line, model.token);
        }
        value = value * 10 + digit;
    }
    next();
    return value;
}

static size_t type_index(int scalar_only)
{
    Type* types = (Type*)model.types.data;
    size_t i;
    for (i = 0; i < model.types.count; ++i)
    {
        if (strcmp(types[i].name.value, model.token) == 0 && (!scalar_only || !types[i].array))
        {
            next();
            return i;
        }
    }
    fail("line %zu: unknown or unsupported type '%s'", model.line, model.token);
    return 0;
}

static void upper(char* result, const char* input)
{
    while (*input)
    {
        *result++ = (char)toupper((unsigned char)*input++);
    }
    *result = '\0';
}

static void parse_function(size_t interface_index)
{
    Function function = {0};
    size_t i;
    char uppercase[NAME_SIZE];
    function.interface_index = interface_index;
    if (is_token("oneway"))
    {
        function.oneway = 1;
        next();
    }
    function.name = identifier(1);
    upper(uppercase, function.name.value);
    if (strcmp(uppercase, "INVALID") == 0)
    {
        fail("function name collides with reserved INVALID ID");
    }
    for (i = 0; i < model.functions.count; ++i)
    {
        char previous[NAME_SIZE];
        upper(previous, ((Function*)model.functions.data)[i].name.value);
        if (strcmp(previous, uppercase) == 0)
        {
            fail("function names collide in generated ID: %s", function.name.value);
        }
    }
    take("(");
    while (!is_token(")"))
    {
        Param parameter = {0};
        if (function.params.count)
        {
            take(",");
        }
        if (is_token("in"))
        {
            parameter.direction = 0;
        }
        else if (is_token("out"))
        {
            parameter.direction = 1;
        }
        else if (is_token("inout"))
        {
            parameter.direction = 2;
        }
        else
        {
            fail("line %zu: expected in/out/inout, got '%s'", model.line, model.token);
        }
        if (function.oneway && parameter.direction != 0)
        {
            fail("%s: oneway cannot have out/inout parameters", function.name.value);
        }
        next();
        parameter.type = type_index(0);
        parameter.name = identifier(0);
        for (i = 0; i < function.params.count; ++i)
        {
            if (strcmp(((Param*)function.params.data)[i].name.value, parameter.name.value) == 0)
            {
                fail("%s: duplicate parameter %s", function.name.value, parameter.name.value);
            }
        }
        *(Param*)append(&function.params, sizeof(Param)) = parameter;
    }
    take(")");
    if (is_token("->"))
    {
        next();
        function.result = ((Type*)model.types.data)[type_index(1)].width;
    }
    take(";");
    if (function.oneway && function.result)
    {
        fail("%s: oneway cannot return a value", function.name.value);
    }
    if (model.functions.count == 65535)
    {
        fail("too many functions (maximum 65535)");
    }
    *(Function*)append(&model.functions, sizeof(Function)) = function;
}

static void parse(const char* input)
{
    unsigned width;
    model.input = input;
    model.line = 1;
    for (width = 1; width <= 8; width *= 2)
    {
        Type* type = (Type*)append(&model.types, sizeof(Type));
        snprintf(type->name.value, NAME_SIZE, "uint%u", width * 8);
        type->width = width;
        type->count = 1;
        *(Name*)append(&model.names, sizeof(Name)) = type->name;
    }
    next();
    take("program");
    (void)identifier(1);
    take(";");
    while (model.token[0])
    {
        if (is_token("const"))
        {
            Constant constant;
            next();
            constant.width = ((Type*)model.types.data)[type_index(1)].width;
            constant.name = identifier(1);
            take("=");
            constant.value = number();
            if (constant.width < 8 && constant.value >= (UINT64_C(1) << (constant.width * 8)))
            {
                fail("constant %s does not fit its type", constant.name.value);
            }
            take(";");
            *(Constant*)append(&model.constants, sizeof(Constant)) = constant;
        }
        else if (is_token("type"))
        {
            Type type = {0};
            uint64_t count = 0;
            size_t i;
            next();
            type.name = identifier(1);
            take("=");
            type.width = ((Type*)model.types.data)[type_index(1)].width;
            type.array = 1;
            take("[");
            if (isdigit((unsigned char)model.token[0]))
            {
                count = number();
            }
            else
            {
                for (i = 0; i < model.constants.count; ++i)
                {
                    Constant* constant = &((Constant*)model.constants.data)[i];
                    if (is_token(constant->name.value))
                    {
                        count = constant->value;
                    }
                }
                next();
            }
            if (count == 0 || count > 65535u / type.width)
            {
                fail("%s: invalid array size (maximum 65535 bytes)", type.name.value);
            }
            type.count = (unsigned)count;
            take("]");
            take(";");
            *(Type*)append(&model.types, sizeof(Type)) = type;
        }
        else if (is_token("interface"))
        {
            size_t index = model.interfaces.count;
            Name name;
            next();
            name = identifier(1);
            *(Name*)append(&model.interfaces, sizeof(Name)) = name;
            take("{");
            while (!is_token("}"))
            {
                parse_function(index);
            }
            take("}");
        }
        else
        {
            fail("line %zu: unexpected declaration '%s'", model.line, model.token);
        }
    }
    if (!model.functions.count)
    {
        fail("expected at least one function");
    }
}

/* SHA-256 over the same canonical schema JSON as the original generator. */
static uint32_t rotate_right(uint32_t value, unsigned bits)
{
    return (value >> bits) | (value << (32 - bits));
}

static void sha256(const Text* input, char digest[65])
{
    static const uint32_t constants[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t hash[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    size_t padded;
    unsigned char* bytes;
    size_t offset;
    unsigned i;
    if (input->size > SIZE_MAX - 72 || input->size > UINT64_MAX / 8)
    {
        fail("schema too large");
    }
    padded = (input->size + 9 + 63) / 64 * 64;
    bytes = (unsigned char*)allocate(padded);
    memset(bytes, 0, padded);
    memcpy(bytes, input->data, input->size);
    bytes[input->size] = 0x80;
    for (i = 0; i < 8; ++i)
    {
        bytes[padded - 1 - i] = (unsigned char)(((uint64_t)input->size * 8) >> (8 * i));
    }
    for (offset = 0; offset < padded; offset += 64)
    {
        uint32_t words[64];
        uint32_t a = hash[0], b = hash[1], c = hash[2], d = hash[3];
        uint32_t e = hash[4], f = hash[5], g = hash[6], h = hash[7];
        for (i = 0; i < 16; ++i)
        {
            const unsigned char* p = bytes + offset + i * 4;
            words[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
        }
        for (i = 16; i < 64; ++i)
        {
            uint32_t x = words[i - 15], y = words[i - 2];
            uint32_t s0 = rotate_right(x, 7) ^ rotate_right(x, 18) ^ (x >> 3);
            uint32_t s1 = rotate_right(y, 17) ^ rotate_right(y, 19) ^ (y >> 10);
            words[i] = words[i - 16] + s0 + words[i - 7] + s1;
        }
        for (i = 0; i < 64; ++i)
        {
            uint32_t s1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
            uint32_t choice = (e & f) ^ (~e & g);
            uint32_t t1 = h + s1 + choice + constants[i] + words[i];
            uint32_t s0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
            uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = s0 + majority;
            h = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        hash[0] += a; hash[1] += b; hash[2] += c; hash[3] += d;
        hash[4] += e; hash[5] += f; hash[6] += g; hash[7] += h;
    }
    free(bytes);
    for (i = 0; i < 8; ++i)
    {
        snprintf(digest + i * 8, 9, "%08" PRIx32, hash[i]);
    }
}

typedef struct { const char* name; const void* value; } Entry;

static int compare_entries(const void* left, const void* right)
{
    return strcmp(((const Entry*)left)->name, ((const Entry*)right)->name);
}

static const char* direction_name(int direction)
{
    return direction == 0 ? "in" : direction == 1 ? "out" : "inout";
}

static void schema_digest(char digest[65])
{
    Text json = {0};
    size_t count = model.constants.count > model.types.count ? model.constants.count : model.types.count;
    Entry* entries = (Entry*)allocate((count ? count : 1) * sizeof(Entry));
    size_t i, j;
    count = 0;
    for (i = 0; i < model.types.count; ++i)
    {
        Type* type = &((Type*)model.types.data)[i];
        if (type->array)
        {
            entries[count].name = type->name.value;
            entries[count++].value = type;
        }
    }
    qsort(entries, count, sizeof(Entry), compare_entries);
    emit(&json, "{\"arrays\":{");
    for (i = 0; i < count; ++i)
    {
        const Type* type = (const Type*)entries[i].value;
        emit(&json, "%s\"%s\":[\"uint%u\",%u]", i ? "," : "", entries[i].name, type->width * 8, type->count);
    }
    emit(&json, "},\"constants\":{");
    for (i = 0; i < model.constants.count; ++i)
    {
        Constant* constant = &((Constant*)model.constants.data)[i];
        entries[i].name = constant->name.value;
        entries[i].value = constant;
    }
    qsort(entries, model.constants.count, sizeof(Entry), compare_entries);
    for (i = 0; i < model.constants.count; ++i)
    {
        const Constant* constant = (const Constant*)entries[i].value;
        emit(&json, "%s\"%s\":[\"uint%u\",%" PRIu64 "]", i ? "," : "", entries[i].name, constant->width * 8, constant->value);
    }
    emit(&json, "},\"format\":1,\"functions\":[");
    for (i = 0; i < model.functions.count; ++i)
    {
        Function* function = &((Function*)model.functions.data)[i];
        const char* interface_name = ((Name*)model.interfaces.data)[function->interface_index].value;
        emit(&json, "%s{\"interface\":\"%s\",\"name\":\"%s\",\"oneway\":%s,\"params\":[", i ? "," : "", interface_name, function->name.value, function->oneway ? "true" : "false");
        for (j = 0; j < function->params.count; ++j)
        {
            Param* param = &((Param*)function->params.data)[j];
            Type* type = &((Type*)model.types.data)[param->type];
            emit(&json, "%s[\"%s\",\"%s\",\"%s\"]", j ? "," : "", direction_name(param->direction), type->name.value, param->name.value);
        }
        emit(&json, "],\"result\":");
        if (function->result)
        {
            emit(&json, "\"uint%u\"", function->result * 8);
        }
        else
        {
            emit(&json, "null");
        }
        emit(&json, "}");
    }
    emit(&json, "]}");
    sha256(&json, digest);
    free(json.data);
    free(entries);
}

static void c_type(Text* out, const Type* type)
{
    if (type->array)
    {
        emit(out, "shm_idl_%s", type->name.value);
    }
    else
    {
        emit(out, "uint%u_t", type->width * 8);
    }
}

static void declaration(Text* out, const Param* param)
{
    Type* type = &((Type*)model.types.data)[param->type];
    if (type->array && param->direction == 0)
    {
        emit(out, "const ");
    }
    c_type(out, type);
    emit(out, "%s%s", !type->array && param->direction != 0 ? "* " : " ", param->name.value);
}

static size_t payload_size(const Function* function, int response)
{
    size_t size = response ? function->result : 0;
    size_t i;
    for (i = 0; i < function->params.count; ++i)
    {
        const Param* param = &((Param*)function->params.data)[i];
        const Type* type = &((Type*)model.types.data)[param->type];
        size_t field_size = (size_t)type->width * type->count;
        if ((response && param->direction != 0) || (!response && param->direction != 1))
        {
            if (field_size > UINT32_MAX - size)
            {
                fail("%s: payload exceeds uint32_t size", function->name.value);
            }
            size += field_size;
        }
    }
    return size;
}

static void codec_field(Text* out, const Type* type, const char* expression,
    const char* buffer, int encode, size_t offset, int server)
{
    char value[NAME_SIZE + 64];
    char base[96];
    const char* outer = server ? "    " : "";
    const char* indent = type->array ? "        " : "    ";
    unsigned byte;
    if (type->array)
    {
        emit(out, "%s    for (size_t shm_gen_i = 0; shm_gen_i < %uu; ++shm_gen_i)\n%s    {\n", outer, type->count, outer);
        snprintf(value, sizeof(value), "%s[shm_gen_i]", expression);
        snprintf(base, sizeof(base), "%zuu + shm_gen_i * %uu", offset, type->width);
    }
    else
    {
        snprintf(value, sizeof(value), "%s", expression);
        snprintf(base, sizeof(base), "%zuu", offset);
    }
    if (encode)
    {
        for (byte = 0; byte < type->width; ++byte)
        {
            emit(out, "%s%s%s[%s + %uu] = (uint8_t)(%s >> %uu);\n", outer, indent, buffer, base, byte, value, byte * 8);
        }
    }
    else
    {
        emit(out, "%s%s%s = (uint%u_t)(", outer, indent, value, type->width * 8);
        for (byte = 0; byte < type->width; ++byte)
        {
            emit(out, "%s((uint%u_t)%s[%s + %uu] << %uu)", byte ? " | " : "", type->width * 8, buffer, base, byte, byte * 8);
        }
        emit(out, ");\n");
    }
    if (type->array)
    {
        emit(out, "%s    }\n", outer);
    }
}

static void codec(Text* out, const Function* function, int response, int server)
{
    const char* buffer = response ? "shm_gen_response" : "shm_gen_request";
    size_t offset = 0;
    size_t i;
    if (response && function->result)
    {
        Type type = {{""}, 0, 1, 0};
        type.width = function->result;
        codec_field(out, &type, server ? "shm_gen_result" : "(*shm_gen_result)", buffer, server, offset, server);
        offset += function->result;
    }
    for (i = 0; i < function->params.count; ++i)
    {
        const Param* param = &((Param*)function->params.data)[i];
        const Type* type = &((Type*)model.types.data)[param->type];
        char expression[NAME_SIZE + 32];
        if ((response && param->direction == 0) || (!response && param->direction == 1))
        {
            continue;
        }
        if (server)
        {
            snprintf(expression, sizeof(expression), "shm_gen_args->%s", param->name.value);
        }
        else if (!type->array && param->direction != 0)
        {
            snprintf(expression, sizeof(expression), "(*%s)", param->name.value);
        }
        else
        {
            snprintf(expression, sizeof(expression), "%s", param->name.value);
        }
        codec_field(out, type, expression, buffer, response == server, offset, server);
        offset += (size_t)type->width * type->count;
    }
}

static void client_signature(Text* out, const Function* function)
{
    size_t i;
    emit(out, "shm_ipc_status shm_call_%s(const shm_ipc_transport* shm_gen_transport", function->name.value);
    for (i = 0; i < function->params.count; ++i)
    {
        emit(out, ", ");
        declaration(out, &((Param*)function->params.data)[i]);
    }
    if (function->result)
    {
        emit(out, ", uint%u_t* shm_gen_result", function->result * 8);
    }
    emit(out, ")");
}

static void generate_client(Text* header, Text* source, const Function* function)
{
    char id[NAME_SIZE];
    size_t i;
    size_t request_size = payload_size(function, 0);
    size_t response_size = payload_size(function, 1);
    upper(id, function->name.value);
    client_signature(header, function);
    emit(header, ";\n");
    client_signature(source, function);
    /* A byte-array event is already in its wire format. Borrow it for the
     * synchronous adapter call instead of placing a large copy on the stack. */
    if (function->oneway && function->params.count == 1)
    {
        const Param* param = &((Param*)function->params.data)[0];
        const Type* type = &((Type*)model.types.data)[param->type];
        if (param->direction == 0 && type->array && type->width == 1)
        {
            emit(source, "\n{\n"
                "    uint8_t shm_gen_response[1];\n"
                "    size_t shm_gen_size = 0;\n"
                "    shm_ipc_status shm_gen_status;\n"
                "    if (shm_gen_transport == NULL || shm_gen_transport->exchange == NULL || %s == NULL)\n"
                "    {\n        return SHM_IPC_INVALID_ARGUMENT;\n    }\n"
                "    shm_gen_status = shm_gen_transport->exchange(\n"
                "        shm_gen_transport->context, SHM_IPC_FUNCTION_%s, SHM_IPC_EVENT,\n"
                "        %s, %zuu, shm_gen_response, 0u, &shm_gen_size);\n"
                "    if (shm_gen_status != SHM_IPC_OK)\n"
                "    {\n        return shm_gen_status;\n    }\n"
                "    return shm_gen_size == 0 ? SHM_IPC_OK : SHM_IPC_INVALID_HEADER;\n}\n\n",
                param->name.value, id, param->name.value, request_size);
            return;
        }
    }
    emit(source, "\n{\n"
        "    uint8_t* shm_gen_request;\n"
        "    uint8_t* shm_gen_response;\n"
        "    size_t shm_gen_size = 0;\n"
        "    shm_ipc_status shm_gen_status;\n"
        "    if (shm_gen_transport == NULL || shm_gen_transport->exchange == NULL");
    for (i = 0; i < function->params.count; ++i)
    {
        Param* param = &((Param*)function->params.data)[i];
        Type* type = &((Type*)model.types.data)[param->type];
        if (param->direction != 0 || type->array)
        {
            emit(source, " || %s == NULL", param->name.value);
        }
    }
    if (function->result)
    {
        emit(source, " || shm_gen_result == NULL");
    }
    emit(source, ")\n    {\n        return SHM_IPC_INVALID_ARGUMENT;\n    }\n");
    emit(source, "    shm_gen_request = shm_ipc_transport_allocate(shm_gen_transport, %zuu);\n"
        "    if (shm_gen_request == NULL) return SHM_IPC_NO_MEMORY;\n"
        "    shm_gen_response = shm_gen_request + %zuu;\n",
        (request_size ? request_size : 1) + (response_size ? response_size : 1),
        request_size ? request_size : 1);
    codec(source, function, 0, 0);
    emit(source, "    shm_gen_status = shm_gen_transport->exchange(\n"
        "        shm_gen_transport->context, SHM_IPC_FUNCTION_%s, %s,\n"
        "        shm_gen_request, %zuu, shm_gen_response, %zuu, &shm_gen_size);\n"
        "    if (shm_gen_status != SHM_IPC_OK)\n"
        "    {\n        shm_ipc_transport_release(shm_gen_transport, shm_gen_request);\n"
        "        return shm_gen_status;\n    }\n"
        "    if (shm_gen_size != %zuu)\n"
        "    {\n        shm_ipc_transport_release(shm_gen_transport, shm_gen_request);\n"
        "        return SHM_IPC_INVALID_HEADER;\n    }\n",
        id, function->oneway ? "SHM_IPC_EVENT" : "SHM_IPC_REQUEST", request_size, response_size, response_size);
    codec(source, function, 1, 0);
    emit(source, "    shm_ipc_transport_release(shm_gen_transport, shm_gen_request);\n"
        "    return SHM_IPC_OK;\n}\n\n");
}

static void application_signature(Text* out, const Function* function)
{
    size_t i;
    if (function->result)
    {
        emit(out, "uint%u_t", function->result * 8);
    }
    else
    {
        emit(out, "void");
    }
    emit(out, " %s(", function->name.value);
    for (i = 0; i < function->params.count; ++i)
    {
        if (i) emit(out, ", ");
        declaration(out, &((Param*)function->params.data)[i]);
    }
    if (!function->params.count) emit(out, "void");
    emit(out, ")");
}

static void generate_application_client(Text* header, Text* source, size_t index)
{
    const char* name = ((Name*)model.interfaces.data)[index].value;
    size_t i, j;
    emit(header, "\n/* Application clients use exact IDL names, parameters and return types.\n"
        " * Oneway returns after publication by the transport, not peer acknowledgement.\n"
        " * Failure invokes on_error; if it returns, the IDL result is zero and\n"
        " * out/inout parameters remain unchanged. No shared last-error state is used. */\n"
        "/** @brief Configure %s once before calling its IDL functions.\n"
        " * Transport is copied; its context must remain alive.\n"
        " * NULL on_error selects abort() on failure. Configure before concurrent use. */\n"
        "shm_ipc_status shm_client_init_%s(const shm_ipc_transport* shm_gen_transport,\n"
        "    shm_ipc_client_error_fn shm_gen_on_error, void* shm_gen_error_context);\n",
        name, name);
    emit(source, "#if !defined(SHM_IPC_SELECT_CLIENT_INTERFACES) || defined(SHM_IPC_CLIENT_%s)\n"
        "static shm_ipc_client shm_gen_client_%s;\n\n"
        "shm_ipc_status shm_client_init_%s(const shm_ipc_transport* shm_gen_transport,\n"
        "    shm_ipc_client_error_fn shm_gen_on_error, void* shm_gen_error_context)\n"
        "{\n"
        "    return shm_ipc_client_init(&shm_gen_client_%s, shm_gen_transport,\n"
        "        shm_gen_on_error, shm_gen_error_context);\n"
        "}\n\n", name, name, name, name);
    for (i = 0; i < model.functions.count; ++i)
    {
        const Function* function = &((Function*)model.functions.data)[i];
        char id[NAME_SIZE];
        if (function->interface_index != index) continue;
        upper(id, function->name.value);
        application_signature(header, function);
        emit(header, ";\n");
        application_signature(source, function);
        emit(source, "\n{\n");
        if (function->result)
        {
            emit(source, "    uint%u_t shm_gen_result = 0;\n", function->result * 8);
        }
        emit(source, "    shm_ipc_status shm_gen_status = shm_call_%s(&shm_gen_client_%s.transport",
            function->name.value, name);
        for (j = 0; j < function->params.count; ++j)
        {
            emit(source, ", %s", ((Param*)function->params.data)[j].name.value);
        }
        if (function->result) emit(source, ", &shm_gen_result");
        emit(source, ");\n"
            "    if (shm_gen_status != SHM_IPC_OK)\n"
            "    {\n"
            "        shm_ipc_client_report_error(&shm_gen_client_%s,\n"
            "            SHM_IPC_FUNCTION_%s, shm_gen_status);\n"
            "    }\n", name, id);
        if (function->result) emit(source, "    return shm_gen_result;\n");
        emit(source, "}\n\n");
    }
    emit(source, "#endif\n\n");
}

static void dispatch_signature(Text* out, const char* interface_name, int with_transport)
{
    emit(out, "shm_ipc_status shm_dispatch_%s%s(", interface_name,
        with_transport ? "_with_transport" : "");
    if (with_transport) emit(out, "const shm_ipc_transport* shm_gen_transport, ");
    emit(out, "const shm_handlers_%s* shm_gen_handlers, "
        "void* shm_gen_context, const shm_ipc_header* shm_gen_header, "
        "const uint8_t* shm_gen_request, uint8_t* shm_gen_response, "
        "size_t shm_gen_capacity, size_t* shm_gen_size)", interface_name);
}

static void generate_case(Text* source, const Function* function)
{
    char id[NAME_SIZE];
    size_t i;
    size_t request_size = payload_size(function, 0);
    size_t response_size = payload_size(function, 1);
    upper(id, function->name.value);
    emit(source, "    case SHM_IPC_FUNCTION_%s:\n    {\n", id);
    if (function->params.count)
    {
        emit(source, "        struct\n        {\n");
        for (i = 0; i < function->params.count; ++i)
        {
            Param* param = &((Param*)function->params.data)[i];
            emit(source, "            ");
            c_type(source, &((Type*)model.types.data)[param->type]);
            emit(source, " %s;\n", param->name.value);
        }
        emit(source, "        }* shm_gen_args;\n");
    }
    if (function->result)
    {
        emit(source, "        uint%u_t shm_gen_result;\n", function->result * 8);
    }
    emit(source, "        if (shm_gen_header->type != %s || shm_gen_header->payload_size != %zuu)\n"
        "        {\n            return SHM_IPC_INVALID_HEADER;\n        }\n",
        function->oneway ? "SHM_IPC_EVENT" : "SHM_IPC_REQUEST", request_size);
    if (request_size)
    {
        emit(source, "        if (shm_gen_request == NULL)\n"
            "        {\n            return SHM_IPC_INVALID_ARGUMENT;\n        }\n");
    }
    if (response_size)
    {
        emit(source, "        if (shm_gen_response == NULL)\n"
            "        {\n            return SHM_IPC_INVALID_ARGUMENT;\n        }\n"
            "        if (shm_gen_capacity < %zuu)\n"
            "        {\n            return SHM_IPC_SHORT_BUFFER;\n        }\n", response_size);
    }
    emit(source, "        if (shm_gen_handlers->%s == NULL)\n"
        "        {\n            return SHM_IPC_FUNCTION_MISMATCH;\n        }\n", function->name.value);
    if (function->params.count)
        emit(source, "        shm_gen_args = shm_ipc_transport_allocate(shm_gen_transport, sizeof(*shm_gen_args));\n"
            "        if (shm_gen_args == NULL) return SHM_IPC_NO_MEMORY;\n"
            "        memset(shm_gen_args, 0, sizeof(*shm_gen_args));\n");
    codec(source, function, 0, 1);
    emit(source, "        %sshm_gen_handlers->%s(shm_gen_context", function->result ? "shm_gen_result = " : "", function->name.value);
    for (i = 0; i < function->params.count; ++i)
    {
        Param* param = &((Param*)function->params.data)[i];
        Type* type = &((Type*)model.types.data)[param->type];
        emit(source, ", %sshm_gen_args->%s", param->direction != 0 && !type->array ? "&" : "", param->name.value);
    }
    emit(source, ");\n");
    codec(source, function, 1, 1);
    if (function->params.count)
        emit(source, "        shm_ipc_transport_release(shm_gen_transport, shm_gen_args);\n");
    emit(source, "        *shm_gen_size = %zuu;\n        return SHM_IPC_OK;\n    }\n", response_size);
}

static void generate_dispatch(Text* header, Text* source, size_t index)
{
    const char* interface_name = ((Name*)model.interfaces.data)[index].value;
    size_t i, j;
    int has_handlers = 0;
    emit(header, "\n/** @brief Application handlers; context and all argument pointers stay local. */\n"
        "typedef struct\n{\n");
    for (i = 0; i < model.functions.count; ++i)
    {
        Function* function = &((Function*)model.functions.data)[i];
        if (function->interface_index != index)
        {
            continue;
        }
        has_handlers = 1;
        if (function->result)
        {
            emit(header, "    uint%u_t", function->result * 8);
        }
        else
        {
            emit(header, "    void");
        }
        emit(header, " (*%s)(void* shm_gen_context", function->name.value);
        for (j = 0; j < function->params.count; ++j)
        {
            emit(header, ", ");
            declaration(header, &((Param*)function->params.data)[j]);
        }
        emit(header, ");\n");
    }
    if (!has_handlers)
    {
        emit(header, "    unsigned char shm_gen_unused;\n");
    }
    emit(header, "} shm_handlers_%s;\n"
        "/* Dispatch only validated packets. On success, frame response payload using\n"
        " * the original function/call IDs. EVENT produces no response packet.\n"
        " * Buffers must not overlap. Handlers must not retain argument pointers.\n"
        " * A dispatch error is returned to the runtime; no reply is synthesized here. */\n", interface_name);
    dispatch_signature(header, interface_name, 0);
    emit(header, ";\n");
    dispatch_signature(header, interface_name, 1);
    emit(header, ";\n");
    dispatch_signature(source, interface_name, 0);
    emit(source, "\n{\n"
        "    return shm_dispatch_%s_with_transport(NULL, shm_gen_handlers, shm_gen_context,\n"
        "        shm_gen_header, shm_gen_request, shm_gen_response, shm_gen_capacity, shm_gen_size);\n}\n\n", interface_name);
    dispatch_signature(source, interface_name, 1);
    emit(source, "\n{\n"
        "    if (shm_gen_handlers == NULL || shm_gen_header == NULL || shm_gen_size == NULL)\n"
        "    {\n        return SHM_IPC_INVALID_ARGUMENT;\n    }\n"
        "    *shm_gen_size = 0;\n"
        "    if (shm_gen_header->flags != 0)\n"
        "    {\n        return SHM_IPC_INVALID_HEADER;\n    }\n"
        "    (void)shm_gen_transport;\n"
        "    (void)shm_gen_context;\n"
        "    (void)shm_gen_request;\n"
        "    (void)shm_gen_response;\n"
        "    (void)shm_gen_capacity;\n"
        "    switch (shm_gen_header->function_id)\n    {\n");
    for (i = 0; i < model.functions.count; ++i)
    {
        Function* function = &((Function*)model.functions.data)[i];
        if (function->interface_index == index)
        {
            generate_case(source, function);
        }
    }
    emit(source, "    default:\n    {\n        return SHM_IPC_FUNCTION_MISMATCH;\n    }\n    }\n}\n\n");
}

static void generate_server_binding(Text* out, size_t index)
{
    const char* name = ((Name*)model.interfaces.data)[index].value;
    size_t i, j;
    emit(out, "\n#ifdef SHM_IPC_SERVER_%s\n", name);
    for (i = 0; i < model.functions.count; ++i)
    {
        const Function* function = &((Function*)model.functions.data)[i];
        if (function->interface_index != index) continue;
        application_signature(out, function);
        emit(out, " __attribute__((weak));\n");
        emit(out, "static inline ");
        if (function->result) emit(out, "uint%u_t", function->result * 8);
        else emit(out, "void");
        emit(out, " shm_gen_handler_%s(void* shm_gen_context", function->name.value);
        for (j = 0; j < function->params.count; ++j)
        {
            emit(out, ", ");
            declaration(out, &((Param*)function->params.data)[j]);
        }
        emit(out, ")\n{\n    (void)shm_gen_context;\n    %s%s(",
            function->result ? "return " : "", function->name.value);
        for (j = 0; j < function->params.count; ++j)
        {
            emit(out, "%s%s", j ? ", " : "", ((Param*)function->params.data)[j].name.value);
        }
        emit(out, ");\n}\n\n");
    }
    emit(out, "/* Unsupported operations remain NULL and dispatch returns FUNCTION_MISMATCH. */\n"
        "static inline shm_ipc_status shm_server_dispatch_%s_with_transport(\n"
        "    const shm_ipc_transport* shm_gen_transport, const shm_ipc_header* shm_gen_header, const uint8_t* shm_gen_request,\n"
        "    uint8_t* shm_gen_response, size_t shm_gen_capacity, size_t* shm_gen_size)\n"
        "{\n    shm_handlers_%s shm_gen_handlers = {0};\n", name, name);
    for (i = 0; i < model.functions.count; ++i)
    {
        const Function* function = &((Function*)model.functions.data)[i];
        if (function->interface_index != index) continue;
        emit(out, "    if (%s != NULL)\n"
            "        shm_gen_handlers.%s = shm_gen_handler_%s;\n",
            function->name.value, function->name.value, function->name.value);
    }
    emit(out, "    return shm_dispatch_%s_with_transport(shm_gen_transport, &shm_gen_handlers, NULL, shm_gen_header,\n"
        "        shm_gen_request, shm_gen_response, shm_gen_capacity, shm_gen_size);\n}\n"
        "static inline shm_ipc_status shm_server_dispatch_%s(\n"
        "    const shm_ipc_header* shm_gen_header, const uint8_t* shm_gen_request,\n"
        "    uint8_t* shm_gen_response, size_t shm_gen_capacity, size_t* shm_gen_size)\n{\n"
        "    return shm_server_dispatch_%s_with_transport(NULL, shm_gen_header, shm_gen_request,\n"
        "        shm_gen_response, shm_gen_capacity, shm_gen_size);\n}\n#endif\n", name, name, name);
}

static void generate(Text output[OUTPUT_COUNT])
{
    const char* banner = "/* Generated by shm_ipc_gen from the interface IDL. DO NOT EDIT. */\n\n";
    Text* ids = &output[0];
    Text* header = &output[1];
    Text* source = &output[2];
    char digest[65];
    size_t i;
    size_t max_payload = 2;
    schema_digest(digest);
    for (i = 0; i < model.functions.count; ++i)
    {
        const Function* function = &((Function*)model.functions.data)[i];
        size_t request = payload_size(function, 0), response = payload_size(function, 1);
        if (request > 65520u || response > 65520u)
            fail("%s: serialized payload exceeds the 65520-byte transport limit", function->name.value);
        if (request > max_payload) max_payload = request;
        if (response > max_payload) max_payload = response;
    }
    emit(ids, "%s#ifndef SHM_IPC_FUNCTION_IDS_H\n#define SHM_IPC_FUNCTION_IDS_H\n\n"
        "/* IDs follow IDL order; rebuild both endpoints after interface changes. */\n"
        "typedef enum\n{\n    SHM_IPC_FUNCTION_INVALID = 0,\n", banner);
    for (i = 0; i < model.functions.count; ++i)
    {
        char id[NAME_SIZE];
        upper(id, ((Function*)model.functions.data)[i].name.value);
        emit(ids, "    SHM_IPC_FUNCTION_%s,\n", id);
    }
    emit(ids, "} shm_ipc_function_id;\n\n#endif\n");
    emit(header, "%s#ifndef SHM_IPC_INTERFACE_H\n#define SHM_IPC_INTERFACE_H\n"
        "#include \"shm_ipc_client.h\"\n#include \"shm_ipc_function_ids.h\"\n"
        "#include \"shm_ipc_schema.h\"\n\n", banner);
    emit(header, "#define SHM_IPC_IDL_MAX_FRAME_BYTES %zuu\n", max_payload + 16);
    for (i = 0; i < model.interfaces.count; ++i)
    {
        size_t j, maximum = 0;
        for (j = 0; j < model.functions.count; ++j)
        {
            const Function* function = &((Function*)model.functions.data)[j];
            size_t response = payload_size(function, 1);
            if (function->interface_index == i && response > maximum) maximum = response;
        }
        emit(header, "#define SHM_IPC_RESPONSE_BYTES_%s %zuu\n",
            ((Name*)model.interfaces.data)[i].value, maximum);
    }
    emit(&output[3], "%s#ifndef SHM_IPC_SCHEMA_H\n#define SHM_IPC_SCHEMA_H\n"
        "#define SHM_IPC_SCHEMA_SHA256 \"%s\"\n#endif\n", banner, digest);
    for (i = 0; i < model.constants.count; ++i)
    {
        Constant* constant = &((Constant*)model.constants.data)[i];
        emit(header, "#define SHM_IDL_%s %" PRIu64 "u\n", constant->name.value, constant->value);
    }
    for (i = 0; i < model.types.count; ++i)
    {
        Type* type = &((Type*)model.types.data)[i];
        if (type->array)
        {
            emit(header, "typedef uint%u_t shm_idl_%s[%u];\n", type->width * 8, type->name.value, type->count);
        }
    }
    emit(header, "\n#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n"
        "/* Explicit-transport clients for runtimes and callers needing per-call status.\n"
        " * Normal application code uses the exact IDL-name functions below.\n"
        " * These clients return transport status; shm_gen_result receives the IDL return value.\n"
        " * Outputs are written only after a successful response of exactly the expected size.\n"
        " * All pointer parameters are required; buffers must not overlap. */\n");
    emit(source, "%s#include \"shm_ipc_interface.h\"\n#include <string.h>\n\n", banner);
    for (i = 0; i < model.functions.count; ++i)
    {
        generate_client(header, source, &((Function*)model.functions.data)[i]);
    }
    for (i = 0; i < model.interfaces.count; ++i)
    {
        generate_application_client(header, source, i);
        generate_dispatch(header, source, i);
    }
    emit(&output[4], "%s#ifndef SHM_IPC_SERVER_H\n#define SHM_IPC_SERVER_H\n"
        "#include \"shm_ipc_interface.h\"\n\n"
        "/* Include only in the receiving adapter, after defining SHM_IPC_SERVER_<interface>.\n"
        " * Implement IDL-named functions in a separate application source that includes\n"
        " * shm_ipc_interface.h. Link that source directly or ensure its archive object\n"
        " * is extracted by a strong reference; weak references alone do not extract it.\n"
        " * Missing implementations are unsupported operations, never no-op stubs. */\n"
        "#if !defined(__GNUC__) && !defined(__clang__)\n"
        "#error Automatic server binding requires weak function references (GCC or Clang)\n"
        "#endif\n"
        "#ifdef __cplusplus\nextern \"C\" {\n#endif\n", banner);
    for (i = 0; i < model.interfaces.count; ++i) generate_server_binding(&output[4], i);
    emit(&output[4], "\n#ifdef __cplusplus\n}\n#endif\n#endif\n");
    /* Match the single final newline used by the original generated source. */
    source->data[--source->size] = '\0';
    emit(header, "\n#ifdef __cplusplus\n}\n#endif\n#endif\n");
}

static void make_directory(const char* path)
{
    if (MAKE_DIR(path) != 0)
    {
#ifdef _WIN32
        struct _stat info;
        if (errno != EEXIST || _stat(path, &info) != 0 || !(info.st_mode & _S_IFDIR))
#else
        struct stat info;
        if (errno != EEXIST || stat(path, &info) != 0 || !S_ISDIR(info.st_mode))
#endif
        {
            fail("cannot create directory %s: %s", path, strerror(errno));
        }
    }
}

static int path_separator(char c)
{
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static void make_parents(char* path)
{
    size_t i;
    size_t start = 1;
#ifdef _WIN32
    if (path_separator(path[0]) && path_separator(path[1]))
    {
        unsigned parts = 0;
        start = 2;
        while (path[start] && parts < 2)
        {
            if (path_separator(path[start]))
            {
                ++parts;
            }
            ++start;
        }
    }
#endif
    for (i = start; path[i]; ++i)
    {
        if (path_separator(path[i]))
        {
            char separator = path[i];
#ifdef _WIN32
            /* Skip Windows drive roots. */
            if (path[i - 1] == ':')
            {
                continue;
            }
#endif
            path[i] = '\0';
            make_directory(path);
            path[i] = separator;
        }
    }
}

static void write_outputs(const char* root, Text output[OUTPUT_COUNT], int check)
{
    static const char* names[] = {"include/shm_ipc_function_ids.h", "include/shm_ipc_interface.h", "source/shm_ipc_interface.c", "include/shm_ipc_schema.h", "include/shm_ipc_server.h"};
    unsigned i;
    for (i = 0; i < OUTPUT_COUNT; ++i)
    {
        Text path = {0};
        size_t length = 0;
        char* previous;
        emit(&path, "%s/%s", root, names[i]);
        previous = read_file(path.data, &length, 1);
        if (previous == NULL || length != output[i].size || memcmp(previous, output[i].data, length) != 0)
        {
            FILE* file;
            if (check)
            {
                fail("generated file is stale: %s", path.data);
            }
            make_parents(path.data);
            file = fopen(path.data, "wb");
            if (file == NULL)
            {
                fail("cannot write %s: %s", path.data, strerror(errno));
            }
            if (fwrite(output[i].data, 1, output[i].size, file) != output[i].size)
            {
                fail("cannot write %s", path.data);
            }
            if (fclose(file) != 0)
            {
                fail("cannot close %s", path.data);
            }
        }
        free(previous);
        free(path.data);
    }
}

static void cleanup(void)
{
    size_t i;
    for (i = 0; i < model.functions.count; ++i)
    {
        free(((Function*)model.functions.data)[i].params.data);
    }
    free(model.constants.data);
    free(model.types.data);
    free(model.functions.data);
    free(model.interfaces.data);
    free(model.names.data);
}

int main(int argc, char** argv)
{
    const char* input_path = NULL;
    const char* output_root = NULL;
    int check = 0;
    int i;
    size_t length;
    char* input;
    Text output[OUTPUT_COUNT] = {{0}};
    for (i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
        {
            puts("Usage: shm_ipc_gen INPUT --output DIRECTORY [--check]\n"
                "Generate C99 IPC clients and dispatchers from an interface IDL.\n"
                "--check verifies generated files without writing them.");
            return EXIT_SUCCESS;
        }
        else if (strcmp(argv[i], "--check") == 0)
        {
            check = 1;
        }
        else if (strcmp(argv[i], "--output") == 0 && i + 1 < argc && output_root == NULL)
        {
            output_root = argv[++i];
        }
        else if (argv[i][0] != '-' && input_path == NULL)
        {
            input_path = argv[i];
        }
        else
        {
            fail("unexpected argument '%s'; use --help", argv[i]);
        }
    }
    if (input_path == NULL || output_root == NULL || !output_root[0])
    {
        fail("expected INPUT --output DIRECTORY; use --help");
    }
    input = read_file(input_path, &length, 0);
    if (memchr(input, '\0', length) != NULL)
    {
        fail("input contains an embedded NUL byte");
    }
    parse(input);
    generate(output);
    write_outputs(output_root, output, check);
    for (i = 0; i < OUTPUT_COUNT; ++i)
    {
        free(output[i].data);
    }
    cleanup();
    free(input);
    return EXIT_SUCCESS;
}

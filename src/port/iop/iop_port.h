// The runtime of the readable port of the IOP modules (plan P5): native replacements of module functions registered with the IOP emulator.
//
// A port function is written as plain C++ with the original's name and parameters (`int CmdMidiOpen(IopPtr<ST_MIDI_OPEN> data)`) and registered
// with IOP_FN. When the IOP reaches the original's address the emulator hands the function a NativeContext; the trampoline reads the arguments
// from a0 to a3, calls the function and writes the result to v0. Imports and functions of the module that are not ported yet are guest code:
// call() runs them (an import is its stub in the module's import table).

#pragma once

#include "iop_ptr.h"

#include "ps2_runtime.h"
#include "ps2x/iop/iop_native.h"

#include <cstdint>
#include <tuple>
#include <type_traits>
#include <vector>

namespace iop
{
    // The context of the native function that is running: the emulator keeps it right when a function calls guest code that runs another
    // native, and when a function that went to sleep is resumed.
    struct ContextRef
    {
        ps2x::iop::NativeContext *operator->() const { return ps2x::iop::currentNativeContext(); }
    };
    inline constexpr ContextRef g_context{};

    [[noreturn]] void fatal(const char *what, uint32_t value);

    // Guest code at an absolute IOP address, run to its return: v0.
    inline uint32_t call(uint32_t address, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
    {
        return g_context->callGuest(address, a0, a1, a2, a3);
    }

    // An import: its stub, run as guest code; `arguments` is how many of a0 to a3 the import takes (the original leaves leftovers in the rest).
    inline uint32_t callImport(uint32_t address, unsigned arguments, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
    {
        g_context->argumentCount(arguments);
        return g_context->callGuest(address, a0, a1, a2, a3);
    }

    // Ends the function by continuing in guest code (a tail call).
    inline void jump(uint32_t address)
    {
        g_context->jump(address);
    }

    inline uint32_t reg(unsigned index) { return g_context->reg(index); }

    // An argument after the fourth, as the caller passed it on its stack (`index` 0 is the fifth). Read it before a Frame moves sp.
    inline uint32_t stackArgument(unsigned index) { return load<uint32_t>(g_context->reg(29) + 0x10u + index * 4u); }
    inline void setReg(unsigned index, uint32_t value) { g_context->setReg(index, value); }

    // Hardware registers (the SPU2, the DMA controller): one load or store each, as the original's lh/sh/lw/sw. While the verifier checks a
    // replacement they are compared with the original's instead of reaching the hardware.
    inline uint16_t hwRead16(uint32_t address) { return static_cast<uint16_t>(g_context->hardwareRead(address, 2)); }
    inline uint32_t hwRead32(uint32_t address) { return g_context->hardwareRead(address, 4); }
    inline void hwWrite16(uint32_t address, uint32_t value) { g_context->hardwareWrite(address, value & 0xFFFFu, 2); }
    inline void hwWrite32(uint32_t address, uint32_t value) { g_context->hardwareWrite(address, value, 4); }

    // A wait of the original (a countdown or a polling loop): IOP time moves on and what falls due meanwhile happens.
    inline void passTime(uint32_t instructions) { g_context->passTime(instructions); }

    // A stack frame like the original function's: the stack pointer moves down by `size` for the call, so locals whose address goes to guest
    // code sit where the original's would (the same stale bytes, which the original's code may read, are there).
    class Frame
    {
    public:
        explicit Frame(uint32_t size) : saved(g_context->reg(29))
        {
            g_context->setReg(29, saved - ((size + 7u) & ~7u));
        }
        ~Frame()
        {
            if (restore)
                g_context->setReg(29, saved);
        }
        Frame(const Frame &) = delete;
        Frame &operator=(const Frame &) = delete;
        // An address relative to the stack pointer inside the frame.
        uint32_t address(uint32_t offset = 0) const { return g_context->reg(29) + offset; }
        // A local variable by the offset the module's debug info gives it: relative to the stack pointer at entry (config/iop/<module>_functions.h, namespace local).
        uint32_t local(int32_t offset) const { return saved + static_cast<uint32_t>(offset); }
        // A function that ends by jumping into guest code (a thread that goes to sleep) leaves its frame as it is.
        void keep() { restore = false; }

        // The frame of a function that went to sleep and is now running again (its code continues where it left off): the stack pointer is
        // already down by the frame, and stays so.
        struct Resumed
        {
        };
        Frame(Resumed, uint32_t size) : saved(g_context->reg(29) + ((size + 7u) & ~7u)), restore(false) {}

    private:
        uint32_t saved;
        bool restore = true;
    };

    struct Registration
    {
        const char *module;
        uint32_t offset;
        ps2x::iop::NativeFunction function;
        const char *name;
        uint32_t cost;
        bool hasResult;
        bool mayBlock;
        uint32_t parkStub;
    };
    std::vector<Registration> &registry();

    struct Registrar
    {
        // `parkStub`: the module offset of the import stub a thread body ends by jumping to (SleepThread, sceSifRpcLoop), 0 for a function that
        // returns; `mayBlock`: the function, or the guest code it calls, can put the thread to sleep (it runs on a fiber).
        Registrar(const char *module, uint32_t offset, ps2x::iop::NativeFunction function, const char *name, bool hasResult, bool mayBlock = false,
                  uint32_t parkStub = 0, uint32_t cost = 0)
        {
            registry().push_back({module, offset, function, name, cost, hasResult, mayBlock, parkStub});
        }
    };

    // Registers every IOP_FN function with the emulator (called once from the override module).
    void install(PS2Runtime &runtime);

    namespace detail
    {
        template <typename A>
        A argument(ps2x::iop::NativeContext &context, unsigned &index)
        {
            static_assert(!std::is_pointer_v<A>, "port functions take IopPtr<T>, not host pointers");
            const uint32_t value = context.reg(index++);
            if constexpr (std::is_integral_v<A> || std::is_enum_v<A>)
                return static_cast<A>(value);
            else
                return A{value}; // IopPtr<T>
        }

        template <typename R>
        uint32_t result(R value)
        {
            if constexpr (std::is_enum_v<R>)
                return static_cast<uint32_t>(static_cast<int32_t>(value));
            else if constexpr (std::is_integral_v<R>)
            {
                if constexpr (std::is_signed_v<R>)
                    return static_cast<uint32_t>(static_cast<int32_t>(value));
                else
                    return static_cast<uint32_t>(value);
            }
            else
                return value.address; // IopPtr<T>
        }

        template <auto Function>
        struct Trampoline;

        template <typename R, typename... Args, R (*Function)(Args...)>
        struct Trampoline<Function>
        {
            static constexpr bool kHasResult = !std::is_void_v<R>;

            static void entry(ps2x::iop::NativeContext &context)
            {
                // a0 to a3 only: a function with more arguments is registered through a wrapper that reads the rest (stackArgument)
                static_assert(sizeof...(Args) <= 4, "IOP_FN functions take at most four arguments; use IOP_FN_ENTRY with a wrapper");
                g_ram = context.ram();
                unsigned index = 4;
                std::tuple<Args...> arguments{argument<Args>(context, index)...};
                if constexpr (std::is_void_v<R>)
                    std::apply(Function, arguments);
                else
                    context.setReg(2, result<R>(std::apply(Function, arguments)));
            }
        };
    }
}

// The same for a function that may put its thread to sleep, directly or in the guest code it calls (it then runs on a fiber, see
// IopSubsystem::registerNative).
#define IOP_FN_BLOCKING(module, name) \
    namespace                         \
    {                                 \
        const ::iop::Registrar iop_registrar_##name{::iop::module::kModule, ::iop::module::offset::name, &::iop::detail::Trampoline<&::iop::module::name>::entry, #name, ::iop::detail::Trampoline<&::iop::module::name>::kHasResult, true}; \
    }

// A thread body: ends by jumping to the import stub `stub` (a SleepThread that returns to the next body, a sceSifRpcLoop that does not return),
// which is where the verifier compares it with the original. `blocking` as for IOP_FN_BLOCKING.
#define IOP_FN_THREAD(module, name, stub, blocking) \
    namespace                                       \
    {                                               \
        const ::iop::Registrar iop_registrar_##name{::iop::module::kModule, ::iop::module::offset::name, &::iop::detail::Trampoline<&::iop::module::name>::entry, #name, ::iop::detail::Trampoline<&::iop::module::name>::kHasResult, blocking, ::iop::module::stub}; \
    }

// Registers `wrapper` (a function of namespace iop::<module>, at most four arguments) as the replacement of the module function `name`
// (a wrapper of a function with more arguments: it reads the rest with stackArgument).
#define IOP_FN_ENTRY(module, name, wrapper) \
    namespace                             \
    {                                     \
        const ::iop::Registrar iop_registrar_##name{::iop::module::kModule, ::iop::module::offset::name, &::iop::detail::Trampoline<&::iop::module::wrapper>::entry, #name, ::iop::detail::Trampoline<&::iop::module::wrapper>::kHasResult}; \
    }

// The same for a function that may put its thread to sleep.
#define IOP_FN_ENTRY_BLOCKING(module, name, wrapper) \
    namespace                                      \
    {                                              \
        const ::iop::Registrar iop_registrar_##name{::iop::module::kModule, ::iop::module::offset::name, &::iop::detail::Trampoline<&::iop::module::wrapper>::entry, #name, ::iop::detail::Trampoline<&::iop::module::wrapper>::kHasResult, true}; \
    }

// Registers `name` (a function of namespace iop::<module>) as the replacement of the module function of the same name.
#define IOP_FN(module, name) \
    namespace             \
    {                     \
        const ::iop::Registrar iop_registrar_##name{::iop::module::kModule, ::iop::module::offset::name, &::iop::detail::Trampoline<&::iop::module::name>::entry, #name, ::iop::detail::Trampoline<&::iop::module::name>::kHasResult}; \
    }

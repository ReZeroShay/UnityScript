#pragma once

#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>

#include <UnityScript/LazyImport.h>

#ifndef US_ASSERT
#    define US_ASSERT assert
#endif

// clang-format off
#ifndef MONO_MAIN_MOD
#    define MONO_MAIN_MOD mono-2.0-bdwgc.dll
#endif
// clang-format on

namespace UnityScript::mono {
    // ---- 错误码 / Result / 句柄 ----------------------------------------------

    enum class ScriptingError : std::uint8_t {
        None = 0,
        BackendNotFound, // 后端模块没加载 / 没导出入口符号
        DomainNotFound,  // 后端模块没加载，或运行时还没初始化完成（可以下一帧重试）
        AssemblyNotFound,
        ClassNotFound,
        MethodNotFound,
        FieldNotFound,
        ImageNotFound,
        InvokeError,
        ManagedException, // 托管侧抛了异常
        InvalidInstaceAddress,
        StaticContextRequired,
        BackendMismatch,
        MonoModuleNotFound = BackendNotFound, // 兼容旧名字
    };

    template <typename T> struct Result {
        using value_type = std::decay_t<T>;
        explicit operator bool() const { return err == ScriptingError::None; }

        T &operator*() {
            US_ASSERT(err == ScriptingError::None);
            return value;
        }

        template <typename F>
            requires std::is_invocable_v<F, T &>
        auto and_then(F &&f) {
            using R = std::invoke_result_t<F, T &>;
            if (!*this)
                return R{err};
            return std::invoke(std::forward<F>(f), value);
        }

        template <typename F>
            requires std::is_invocable_v<F, T &>
        auto transform(F &&f) {
            using U = std::invoke_result_t<F, T &>;
            if (!*this)
                return Result<U>{err};
            return Result<U>{ScriptingError::None, std::invoke(std::forward<F>(f), value)};
        }
        ScriptingError err = ScriptingError::None;
        value_type value{};
    };
    template <> struct Result<void> {
        explicit operator bool() const { return err == ScriptingError::None; }
        ScriptingError err = ScriptingError::None;
    };

    // 后端无关的句柄。MonoClass* / MonoMethod* 这些布局各不相同，
    // 这里只做不透明指针用，解引用一律经过本后端的 Context。
    struct Assembly;
    struct Image;
    struct Class;
    struct Method;
    struct Field;

    // 兼容旧名字
    using MonoAssembly = Assembly;
    using MonoImage = Image;
    using MonoClass = Class;
    using MonoMethod = Method;
    using MonoClassField = Field;

    // FieldRef::klass 是真正声明这个字段的类（Mono 读静态字段要用它的 vtable）。
    struct FieldRef {
        Class *klass{nullptr};
        Field *field{nullptr};
    };

    // ---- Mono 后端 -----------------------------------------------------------

    using LI::as;

    // 底层 API。全部惰性解析，函数名就是导出名，不能改。
    namespace api {
        inline auto rootDomain() -> void * {
            // 模块没加载时直接返回空：LazyInvoke 对缺失的导出会断言，Release 下则是空指针调用。
            if (LazyImportMod(MONO_MAIN_MOD).cached() == nullptr)
                return nullptr;
            return LazyInvoke(MONO_MAIN_MOD, mono_get_root_domain)(as<void *>);
        }
        inline auto threadAttach(void *domain) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_thread_attach)(as<void *>, domain);
        }
        inline auto jitThreadAttach(void *domain) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_jit_thread_attach)(as<void *>, domain);
        }
        inline auto threadDetach(void *thread) { LazyInvoke(MONO_MAIN_MOD, mono_thread_detach)(as<void>, thread); }
        inline auto threadCurrent() -> void * { return LazyInvoke(MONO_MAIN_MOD, mono_thread_current)(as<void *>); }
        inline auto assemblyOpen(void *domain, const char *name) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_domain_assembly_open)(as<void *>, domain, name);
        }
        inline auto assemblyGetImage(void *assembly) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_assembly_get_image)(as<void *>, assembly);
        }
        inline auto imageLoaded(const char *name) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_image_loaded)(as<void *>, name);
        }
        inline auto classFromName(void *image, const char *ns, const char *name) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_class_from_name)(as<void *>, image, ns, name);
        }
        inline auto classGetMethodFromName(void *klass, const char *name, int paramCount) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_class_get_method_from_name)(as<void *>, klass, name, paramCount);
        }
        inline auto classGetFieldFromName(void *klass, const char *name) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_class_get_field_from_name)(as<void *>, klass, name);
        }
        inline auto classGetParent(void *klass) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_class_get_parent)(as<void *>, klass);
        }
        inline auto classVTable(void *domain, void *klass) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_class_vtable)(as<void *>, domain, klass);
        }
        inline auto fieldGetValue(void *obj, void *field, void *out) {
            LazyInvoke(MONO_MAIN_MOD, mono_field_get_value)(as<void>, obj, field, out);
        }
        inline auto fieldSetValue(void *obj, void *field, const void *value) {
            LazyInvoke(MONO_MAIN_MOD, mono_field_set_value)(as<void>, obj, field, const_cast<void *>(value));
        }
        inline auto fieldStaticGetValue(void *vtable, void *field, void *out) {
            LazyInvoke(MONO_MAIN_MOD, mono_field_static_get_value)(as<void>, vtable, field, out);
        }
        inline auto fieldStaticSetValue(void *vtable, void *field, const void *value) {
            LazyInvoke(MONO_MAIN_MOD, mono_field_static_set_value)(as<void>, vtable, field, const_cast<void *>(value));
        }
        inline auto fieldOffset(void *field) -> std::int32_t {
            return LazyInvoke(MONO_MAIN_MOD, mono_field_get_offset)(as<std::int32_t>, field);
        }
        inline auto compileMethod(void *method) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_compile_method)(as<void *>, method);
        }
        inline auto runtimeClassInit(void *vtable) {
            LazyInvoke(MONO_MAIN_MOD, mono_runtime_class_init)(as<void>, vtable);
        }
        inline auto runtimeInvoke(void *method, void *obj, void **params, void **exception) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_runtime_invoke)(as<void *>, method, obj, params, exception);
        }
        inline auto objectUnbox(void *obj) -> void * {
            return LazyInvoke(MONO_MAIN_MOD, mono_object_unbox)(as<void *>, obj);
        }
    } // namespace api

    // Mono 后端的上下文。线程 attach 是每线程一次，重复调用幂等。
    class Context {
      public:
        Context() = default;
        Context(const Context &) = delete;
        auto operator=(const Context &) -> Context & = delete;
        Context(Context &&) = delete;
        auto operator=(Context &&) -> Context & = delete;
        ~Context() = default;

        static constexpr const char *BackendName = "mono";
        auto backendName() const -> const char * { return BackendName; }
        // 运行时还没起来时 mono_get_root_domain 会是空的，下一帧再试即可。
        auto isReady() -> bool { return ensureDomain(); }
        auto domain() const -> void * { return Domain; }

        auto AttachCurrentThread() -> void {
            if (!ensureDomain())
                return;
            if (threadAttached())
                return;
            api::threadAttach(Domain);
            api::jitThreadAttach(Domain);
            threadAttached() = true;
        }
        auto DetachCurrentThread() -> void {
            if (!threadAttached())
                return;
            // mono_thread_detach 需要线程对象而不是 domain，且只能 detach 自己。
            if (void *current = api::threadCurrent())
                api::threadDetach(current);
            threadAttached() = false;
        }

        auto findAssembly(std::string_view assemblyName) -> Result<Assembly *> {
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound, nullptr};
            AttachCurrentThread();

            const std::string name(assemblyName);
            void *assembly = api::assemblyOpen(Domain, name.c_str());
            if (assembly == nullptr)
                return {ScriptingError::AssemblyNotFound, nullptr};
            return {ScriptingError::None, static_cast<Assembly *>(assembly)};
        }

        auto findImage(std::string_view imageName) -> Result<Image *> {
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound, nullptr};
            AttachCurrentThread();

            const std::string name(imageName);
            void *image = api::imageLoaded(name.c_str());
            if (image == nullptr) {
                auto assembly = findAssembly(name);
                if (!assembly)
                    return {assembly.err, nullptr};
                image = api::assemblyGetImage(assembly.value);
            }
            if (image == nullptr)
                return {ScriptingError::ImageNotFound, nullptr};
            return {ScriptingError::None, static_cast<Image *>(image)};
        }

        auto findClassFromImage(Image *image, std::string_view ns, std::string_view className) -> Result<Class *> {
            if (image == nullptr)
                return {ScriptingError::ImageNotFound, nullptr};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound, nullptr};

            const std::string nsName(ns);
            const std::string klassName(className);
            void *klass = api::classFromName(image, nsName.c_str(), klassName.c_str());
            if (klass == nullptr)
                return {ScriptingError::ClassNotFound, nullptr};
            return {ScriptingError::None, static_cast<Class *>(klass)};
        }

        // paramCount 为空时按名字匹配任意参数个数（-1 表示忽略参数个数）。
        // TODO 无法区分同参数个数的不同类型重载。
        auto findMethod(Class *klass, std::string_view name, std::optional<std::uint32_t> paramCount = std::nullopt)
            -> Result<Method *> {
            if (klass == nullptr)
                return {ScriptingError::ClassNotFound, nullptr};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound, nullptr};

            const std::string methodName(name);
            const int count = paramCount.has_value() ? static_cast<int>(*paramCount) : -1;
            // mono_class_get_method_from_name 只查当前类，方法经常声明在基类上，沿基类链找。
            void *method = nullptr;
            for (Class *current = klass, *next = nullptr; current != nullptr; current = next) {
                method = api::classGetMethodFromName(current, methodName.c_str(), count);
                if (method != nullptr)
                    break;
                next = static_cast<Class *>(api::classGetParent(current));
            }
            if (method == nullptr)
                return {ScriptingError::MethodNotFound, nullptr};
            return {ScriptingError::None, static_cast<Method *>(method)};
        }

        // 返回的 FieldRef::klass 是真正声明这个字段的类（Mono 读静态字段要用它的 vtable）。
        auto findField(Class *klass, std::string_view name) -> Result<FieldRef> {
            if (klass == nullptr)
                return {ScriptingError::ClassNotFound, {}};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound, {}};

            const std::string fieldName(name);
            // mono_class_get_field_from_name 只查当前类，字段经常声明在基类上，沿基类链找。
            void *field = nullptr;
            Class *declaring = nullptr;
            for (Class *current = klass, *next = nullptr; current != nullptr; current = next) {
                field = api::classGetFieldFromName(current, fieldName.c_str());
                if (field != nullptr) {
                    declaring = current;
                    break;
                }
                next = static_cast<Class *>(api::classGetParent(current));
            }
            if (field == nullptr)
                return {ScriptingError::FieldNotFound, {}};

            return {ScriptingError::None, FieldRef{declaring, static_cast<Field *>(field)}};
        }

        auto fieldGet(void *instance, Field *field, void *out) -> Result<void> {
            if (field == nullptr)
                return {ScriptingError::FieldNotFound};
            if (instance == nullptr)
                return {ScriptingError::StaticContextRequired};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound};

            api::fieldGetValue(instance, field, out);
            return {ScriptingError::None};
        }
        auto fieldSet(void *instance, Field *field, const void *value) -> Result<void> {
            if (field == nullptr)
                return {ScriptingError::FieldNotFound};
            if (instance == nullptr)
                return {ScriptingError::StaticContextRequired};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound};

            api::fieldSetValue(instance, field, value);
            return {ScriptingError::None};
        }

        // Mono 的静态字段读写需要类的 vtable。
        auto fieldGetStatic(Class *klass, Field *field, void *out) -> Result<void> {
            if (field == nullptr)
                return {ScriptingError::FieldNotFound};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound};

            void *vtable = classVTable(klass);
            if (vtable == nullptr)
                return {ScriptingError::InvokeError};
            api::fieldStaticGetValue(vtable, field, out);
            return {ScriptingError::None};
        }
        auto fieldSetStatic(Class *klass, Field *field, const void *value) -> Result<void> {
            if (field == nullptr)
                return {ScriptingError::FieldNotFound};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound};

            void *vtable = classVTable(klass);
            if (vtable == nullptr)
                return {ScriptingError::InvokeError};
            api::fieldStaticSetValue(vtable, field, value);
            return {ScriptingError::None};
        }

        // 静态字段返回 -1，不能拿来直接做内存读写。
        auto fieldOffset(Field *field) -> Result<std::int32_t> {
            if (field == nullptr)
                return {ScriptingError::FieldNotFound, 0};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound, 0};
            return {ScriptingError::None, api::fieldOffset(field)};
        }

        // 触发类初始化（.cctor）
        auto initializeClass(Class *klass) -> Result<void> {
            if (klass == nullptr)
                return {ScriptingError::ClassNotFound};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound};

            void *vtable = classVTable(klass);
            if (vtable == nullptr)
                return {ScriptingError::InvokeError};
            api::runtimeClassInit(vtable);
            return {ScriptingError::None};
        }

        // JIT 编译后取原生入口地址。
        auto methodAddress(Method *method) -> Result<void *> {
            if (method == nullptr)
                return {ScriptingError::MethodNotFound, nullptr};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound, nullptr};

            void *address = api::compileMethod(method);
            if (address == nullptr)
                return {ScriptingError::InvokeError, nullptr};
            return {ScriptingError::None, address};
        }

        auto invokeRaw(Method *method, void *instance, void **params, std::size_t paramCount) -> Result<void *> {
            if (method == nullptr)
                return {ScriptingError::MethodNotFound, nullptr};
            if (!ensureDomain())
                return {ScriptingError::DomainNotFound, nullptr};

            void *exception = nullptr;
            void *result = api::runtimeInvoke(method, instance, paramCount ? params : nullptr, &exception);
            if (exception != nullptr)
                return {ScriptingError::ManagedException, nullptr};
            return {ScriptingError::None, result};
        }

        // R 为 void：丢弃返回值；R 为指针：直接返回引用对象；
        // R 为平凡可拷贝的值类型：自动拆箱后 memcpy。
        template <typename R>
        auto invokeAs(Method *method, void *instance, void **params, std::size_t paramCount) -> Result<R> {
            if (method == nullptr) {
                if constexpr (std::is_void_v<R>)
                    return {ScriptingError::MethodNotFound};
                else
                    return {ScriptingError::MethodNotFound, {}};
            }

            auto raw = invokeRaw(method, instance, params, paramCount);
            if (!raw) {
                if constexpr (std::is_void_v<R>)
                    return {raw.err};
                else
                    return {raw.err, {}};
            }

            if constexpr (std::is_void_v<R>) {
                return {ScriptingError::None};
            } else if constexpr (std::is_pointer_v<R>) {
                return {ScriptingError::None, static_cast<R>(raw.value)};
            } else {
                if (raw.value == nullptr)
                    return {ScriptingError::InvokeError, {}};
                void *unboxed = api::objectUnbox(raw.value);
                if (unboxed == nullptr)
                    return {ScriptingError::InvokeError, {}};
                R value{};
                std::memcpy(&value, unboxed, sizeof(R));
                return {ScriptingError::None, value};
            }
        }

      private:
        static auto threadAttached() -> bool & {
            static thread_local bool attached = false;
            return attached;
        }

        // mono_get_root_domain 在运行时初始化完成后才有值，允许失败重试。
        auto ensureDomain() -> bool {
            if (Domain == nullptr)
                Domain = api::rootDomain();
            return Domain != nullptr;
        }

        auto classVTable(Class *klass) -> void * {
            if (klass == nullptr)
                return nullptr;
            {
                std::scoped_lock<std::mutex> lock(VTableMutex);
                if (auto it = VTables.find(klass); it != VTables.end())
                    return it->second;
            }
            void *vtable = api::classVTable(Domain, klass);
            if (vtable == nullptr)
                return nullptr;
            {
                std::scoped_lock<std::mutex> lock(VTableMutex);
                VTables.emplace(klass, vtable);
            }
            return vtable;
        }

        std::mutex VTableMutex;
        std::unordered_map<Class *, void *> VTables;
        void *Domain = nullptr;
    };

    // ---- 解析 / 构建（在上面完整的 Context 之下，不再需要模板参数） ----------
    // 解析好的句柄：元数据指针在进程生命周期内稳定，解析一次后每帧直接用，
    // 不再重复 模块名 → 类名 → 字段名 的查找。由 *BuilderT::bind() 产出：
    //
    //     auto hp = fromAssembly(context, "Game.dll").klass("", "Player").field("HP").bind();
    //     if (!hp) { /* hp.err 说明哪一步失败，可以下一帧重试 */ }
    //     // 之后每帧只做这一次读取，不查名字：
    //     hp.value.get<void *>(instance);
    class BoundFieldT {
      public:
        BoundFieldT() = default;
        BoundFieldT(Context &context, FieldRef ref) : Backend(&context), Ref(ref) {}

        explicit operator bool() const { return Ref.field != nullptr; }
        auto ref() const -> FieldRef { return Ref; }

        // obj 为空表示读静态字段；语义与 FieldBuilderT::get 相同，只是不再重新解析。
        template <typename T>
            requires std::default_initializable<T> && std::is_trivially_copyable_v<T>
        auto get(void *obj) -> Result<T> {
            if (Backend == nullptr || Ref.field == nullptr)
                return {ScriptingError::FieldNotFound, {}};

            T value{};
            auto status =
                obj ? Backend->fieldGet(obj, Ref.field, &value) : Backend->fieldGetStatic(Ref.klass, Ref.field, &value);
            if (!status)
                return {status.err, value};
            return {ScriptingError::None, value};
        }

        template <typename T>
            requires std::is_trivially_copyable_v<T>
        auto set(void *obj, const T &value) -> Result<void> {
            if (Backend == nullptr || Ref.field == nullptr)
                return {ScriptingError::FieldNotFound};

            if (obj)
                return Backend->fieldSet(obj, Ref.field, &value);
            return Backend->fieldSetStatic(Ref.klass, Ref.field, &value);
        }

        auto offset() -> Result<std::int32_t> {
            if (Backend == nullptr || Ref.field == nullptr)
                return {ScriptingError::FieldNotFound, 0};
            return Backend->fieldOffset(Ref.field);
        }

      private:
        Context *Backend{};
        FieldRef Ref{};
    };

    class BoundMethodT {
      public:
        BoundMethodT() = default;
        BoundMethodT(Context &context, Method *method) : Backend(&context), Target(method) {}

        explicit operator bool() const { return Backend != nullptr && Target != nullptr; }
        auto target() const -> Method * { return Target; }

        auto address() -> Result<void *> {
            if (Backend == nullptr || Target == nullptr)
                return {ScriptingError::MethodNotFound, nullptr};
            return Backend->methodAddress(Target);
        }

        // 与 MethodBuilderT::invoke 相同，参数按值传入、走 runtime_invoke。
        template <typename R, typename... Args> auto invoke(void *instance, Args... args) -> Result<R> {
            if (Backend == nullptr || Target == nullptr) {
                if constexpr (std::is_void_v<R>)
                    return {ScriptingError::MethodNotFound};
                else
                    return {ScriptingError::MethodNotFound, {}};
            }

            if constexpr (sizeof...(Args) == 0) {
                return Backend->template invokeAs<R>(Target, instance, nullptr, 0);
            } else {
                void *params[sizeof...(Args)]{};
                std::size_t index = 0;
                ((params[index++] = const_cast<void *>(static_cast<const void *>(&args))), ...);
                return Backend->template invokeAs<R>(Target, instance, params, sizeof...(Args));
            }
        }

      private:
        Context *Backend{};
        Method *Target{};
    };

    class MethodBuilderT {
      public:
        MethodBuilderT(Context &context, std::string module, std::string ns, std::string klass, std::string method)
            : Backend(context), ModuleName(std::move(module)), Namespace(std::move(ns)), ClassName(std::move(klass)),
              MethodName(std::move(method)) {}

        // 兼容旧调用：不传 namespace 时等同于全局命名空间。
        MethodBuilderT(Context &context, std::string module, std::string klass, std::string method)
            : MethodBuilderT(context, std::move(module), {}, std::move(klass), std::move(method)) {}

        auto resolve() -> Result<Method *> {
            return Backend.findImage(ModuleName)
                .and_then([&](Image *img) { return Backend.findClassFromImage(img, Namespace, ClassName); })
                .and_then([&](Class *klass) { return Backend.findMethod(klass, MethodName); });
        }
        auto resolve(std::uint32_t paramCount) -> Result<Method *> {
            return Backend.findImage(ModuleName)
                .and_then([&](Image *img) { return Backend.findClassFromImage(img, Namespace, ClassName); })
                .and_then([&](Class *klass) { return Backend.findMethod(klass, MethodName, paramCount); });
        }

        // 原生函数地址。Mono 的调用约定是 (this, args...)。
        auto address() -> Result<void *> {
            return resolve().and_then([this](Method *method) { return Backend.methodAddress(method); });
        }

        // 解析一次，返回每帧可以直接用的句柄。类名/方法名写错时用 resolve() 看错误码。
        auto bind() -> Result<BoundMethodT> {
            auto resolved = resolve();
            if (!resolved)
                return {resolved.err, {}};
            return {ScriptingError::None, BoundMethodT(Backend, resolved.value)};
        }
        auto bind(std::uint32_t paramCount) -> Result<BoundMethodT> {
            auto resolved = resolve(paramCount);
            if (!resolved)
                return {resolved.err, {}};
            return {ScriptingError::None, BoundMethodT(Backend, resolved.value)};
        }

        // 走 runtime_invoke，两个后端语义一致；参数按值传入。
        template <typename R, typename... Args> auto invoke(void *instance, Args... args) -> Result<R> {
            auto resolved = resolve();
            if (resolved)
                return BoundMethodT(Backend, resolved.value).template invoke<R>(instance, args...);

            if constexpr (std::is_void_v<R>)
                return {resolved.err};
            else
                return {resolved.err, {}};
        }

      private:
        Context &Backend;
        std::string ModuleName;
        std::string Namespace;
        std::string ClassName;
        std::string MethodName;
    };

    class FieldBuilderT {
      public:
        FieldBuilderT(Context &context, std::string module, std::string ns, std::string klass, std::string field)
            : Backend(context), ModuleName(std::move(module)), Namespace(std::move(ns)), ClassName(std::move(klass)),
              FieldName(std::move(field)) {}

        // 兼容旧调用：不传 namespace 时等同于全局命名空间。
        FieldBuilderT(Context &context, std::string module, std::string klass, std::string field)
            : FieldBuilderT(context, std::move(module), {}, std::move(klass), std::move(field)) {}

        // 找不到时后端会沿基类链继续找，返回的 FieldRef::klass 是真正声明这个字段的类。
        auto resolve() -> Result<FieldRef> {
            auto klass = Backend.findImage(ModuleName).and_then([&](Image *img) {
                return Backend.findClassFromImage(img, Namespace, ClassName);
            });
            if (!klass)
                return {klass.err, {}};
            return Backend.findField(klass.value, FieldName);
        }

        // 解析一次，返回每帧可以直接用的句柄。类名/字段名写错时用 resolve() 看错误码。
        auto bind() -> Result<BoundFieldT> {
            auto ref = resolve();
            if (!ref)
                return {ref.err, {}};
            return {ScriptingError::None, BoundFieldT(Backend, ref.value)};
        }

        // obj 为空表示读静态字段。
        template <typename T>
            requires std::default_initializable<T> && std::is_trivially_copyable_v<T>
        auto get(void *obj) -> Result<T> {
            auto ref = resolve();
            if (!ref)
                return {ref.err, {}};
            return BoundFieldT(Backend, ref.value).template get<T>(obj);
        }

        template <typename T>
            requires std::is_trivially_copyable_v<T>
        auto set(void *obj, const T &value) -> Result<void> {
            auto ref = resolve();
            if (!ref)
                return {ref.err};
            return BoundFieldT(Backend, ref.value).set(obj, value);
        }

        template <typename T>
            requires std::default_initializable<T> && std::is_trivially_copyable_v<T>
        auto getStaticField() -> Result<T> {
            return get<T>(nullptr);
        }

        template <typename T>
            requires std::is_trivially_copyable_v<T>
        auto setStaticField(const T &value) -> Result<void> {
            return set(nullptr, value);
        }

        // 直接内存访问用：对象首地址 + 偏移。静态字段的偏移不可用于内存读写。
        auto offset() -> Result<std::int32_t> {
            auto ref = resolve();
            if (!ref)
                return {ref.err, 0};
            return BoundFieldT(Backend, ref.value).offset();
        }

      private:
        Context &Backend;
        std::string ModuleName;
        std::string Namespace;
        std::string ClassName;
        std::string FieldName;
    };

    class ClassBuilderT {
      public:
        ClassBuilderT(Context &context, std::string module, std::string ns, std::string klass)
            : Backend(context), ModuleName(std::move(module)), Namespace(std::move(ns)), ClassName(std::move(klass)) {}

        auto field(std::string_view name) -> FieldBuilderT {
            return FieldBuilderT(Backend, ModuleName, Namespace, ClassName, std::string(name));
        }
        auto method(std::string_view name) -> MethodBuilderT {
            return MethodBuilderT(Backend, ModuleName, Namespace, ClassName, std::string(name));
        }
        // 与 field 相同，静态与否由取值时对象是否为空决定。
        auto staticField(std::string_view name) -> FieldBuilderT { return field(name); }

        auto resolve() -> Result<Class *> {
            return Backend.findImage(ModuleName).and_then([&](Image *img) {
                return Backend.findClassFromImage(img, Namespace, ClassName);
            });
        }

        // 触发类初始化（.cctor）
        auto initialize() -> Result<void> {
            auto klass = resolve();
            if (!klass)
                return {klass.err};
            return Backend.initializeClass(klass.value);
        }

        auto ns() const -> const std::string & { return Namespace; }

      private:
        Context &Backend;
        std::string ModuleName;
        std::string Namespace;
        std::string ClassName;
    };

    class ModuleBuilderT {
      public:
        ModuleBuilderT(Context &context, std::string module) : Backend(context), ModuleName(std::move(module)) {}

        auto klass(std::string_view ns, std::string_view name) -> ClassBuilderT {
            return ClassBuilderT(Backend, ModuleName, std::string(ns), std::string(name));
        }

        auto image() -> Result<Image *> { return Backend.findImage(ModuleName); }
        auto name() const -> const std::string & { return ModuleName; }

      private:
        Context &Backend;
        std::string ModuleName;
    };

    inline auto fromAssembly(Context &context, std::string_view name) -> ModuleBuilderT {
        return ModuleBuilderT(context, std::string(name));
    }
} // namespace UnityScript::mono

namespace UnityScript {
    // 兼容旧名字
    using MonoContext = mono::Context;
} // namespace UnityScript

#ifndef ECS_H_INCLUDED
#define ECS_H_INCLUDED

#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include <structure/Arena.h>
#include <structure/DynamicArray.h>
#include <structure/MultiDynamicArray.h>
#include <structure/Registry.h>
#include <typereg.h>

#include <ecs/ComponentMetadata.h>
#include <ecs/ComponentView.h>
#include <ecs/Storage.h>

#include <utils/Invoke.h>
#include <utils/perf.h>

struct ECS;

struct Entity {
    uint32_t entityID;
    ECS* ecs;

    template <typename T>
    inline uint32_t addComponent(T&& component);

    template <typename T>
    inline bool setComponent(T&& component);

    template <typename T>
    inline void removeComponent();

    template <typename T>
    inline bool getComponent(T& out);

    template <typename T>
    inline T* getComponentPtr();

    template <typename T>
    inline uint32_t getComponentCount();

    template <typename T>
    inline uint32_t getComponents(T* const ptr);
};

template <typename... Ts>
struct ECSViewIterator {
private:
    constexpr static std::index_sequence_for<Ts...> INDICES = std::index_sequence_for<Ts...>{};
    using ElementType = std::tuple<uint32_t, ComponentView<Ts>...>;

    ECS* ecs;
    DynamicArray<uint32_t>* entitySet;

    uint32_t index;
    uint32_t componentIDs[sizeof...(Ts)];

    template <size_t... Is>
    inline bool findComponents(uint32_t entityID, std::index_sequence<Is...>);

    template <size_t... Is>
    inline ElementType dereference(std::index_sequence<Is...>);

    void advance() {
        while (index < entitySet->size()) {
            uint32_t entityID = (*entitySet)[index];
            if (findComponents(entityID, std::index_sequence_for<Ts...>{})) {
                break;
            }
            ++index;
        }
    }

public:
    ECSViewIterator(ECS* ecs, DynamicArray<uint32_t>* entitySet) : ecs(ecs), entitySet(entitySet), index(0u) {
        advance();
    }

    ElementType operator*() {
        return dereference(std::index_sequence_for<Ts...>{});
    }

    ECSViewIterator& operator++() {
        ++index;
        advance();
        return *this;
    }

    explicit inline operator bool() const {
        return index < entitySet->size();
    }

    bool operator!=(int) const {
        return static_cast<bool>(*this);
    }
};

template <typename... Ts>
struct ECSView {
private:
    ECS* ecs;
    DynamicArray<uint32_t>* entitySet;

public:
    ECSView(ECS* ecs, DynamicArray<uint32_t>* entitySet) : ecs(ecs), entitySet(entitySet) {
    }

    ECSViewIterator<Ts...> begin();

    int end() {
        return 0;
    }
};

struct ComponentReflection {
    void* (*allocateStorage)(Arena&);
    uint32_t (*createAndAddComponent)(void*, uint32_t);
    void (*removeComponent)(void*, uint32_t);
    void (*removeComponentByID)(void*, uint32_t, uint32_t);
    void* (*getComponentPtr)(void*, uint32_t);
    bool (*isComponentValid)(void*, uint32_t);
    void* (*getPtr)(void*, uint32_t);
    void (*read)(void*, uint32_t, void*);
    void (*write)(void*, uint32_t, void*);
};

struct ComponentRegistry {
private:
    template <typename T>
    inline static T defaultConstruct() {
        return T{};
    }

public:
    inline static DynamicArray<ComponentMetadata> metadata;
    inline static DynamicArray<ComponentReflection> reflection;

    template <typename T, T (*Create)() = defaultConstruct<T>>
    inline static void registerComponentType();

    static void registerBuiltInComponents();
};

enum UpdateOrder : uint8_t {
    PRE_PHYSICS,
    PHYSICS,
    POST_PHYSICS,
    FRAME,
    POST_FRAME,
};

struct ECS {
private:
    constexpr static uint32_t TYPE_SHIFT = 48u;
    constexpr static uint64_t TYPE_MASK = 0xFFFF000000000000ull;
    constexpr static uint64_t ID_MASK = 0x0000FFFFFFFFFFFFull;

    template <typename T>
    inline static T defaultConstruct() {
        return T{};
    }

    struct ComponentListener {
        void* instance;
        void (*onAdded)(void*, Entity, uint32_t);
        void (*onRemoved)(void*, Entity, uint32_t);
    };

    template <typename... Ts>
    struct SystemCallback {
        void* instance;
        void (*func)(void*, Ts...);
    };

    DynamicArray<void*> storages;

    DynamicArray<DynamicArray<ComponentListener>> listeners;

    DynamicArray<SystemCallback<>> setupCallbacks;

    DynamicArray<SystemCallback<double>> prePhysicsUpdateCallbacks;
    DynamicArray<SystemCallback<double>> physicsUpdateCallbacks;
    DynamicArray<SystemCallback<double>> postPhysicsUpdateCallbacks;
    DynamicArray<SystemCallback<double>> frameUpdateCallbacks;
    DynamicArray<SystemCallback<double>> postFrameUpdateCallbacks;

    Registry entityRegistry;

    double fixedDT;
    double remaining;

    uint64_t** entities;
    uint32_t* componentCount;
    uint32_t* componentCapacity;

    uint32_t entityCount;
    uint32_t entityCapacity;

    void ensureEntityCapacity(uint32_t cap) {
        if (cap <= entityCapacity) {
            return;
        }
        cap = (cap * 3u) >> 1u;
        void* ptr = alloc<uint8_t>(cap * (sizeof(uint64_t*) + 2u * sizeof(uint32_t)));
        uint64_t** newEntities = reinterpret_cast<uint64_t**>(ptr);
        uint32_t* newComponentCount = reinterpret_cast<uint32_t*>(newEntities + cap);
        uint32_t* newComponentCapacity = newComponentCount + cap;
        if (entities) {
            std::memcpy(newEntities, entities, entityCapacity * sizeof(uint64_t*));
            std::memcpy(newComponentCount, componentCount, entityCapacity * sizeof(uint32_t));
            std::memcpy(newComponentCapacity, componentCapacity, entityCapacity * sizeof(uint32_t));
            free(entities);
        }
        entities = newEntities;
        componentCount = newComponentCount;
        componentCapacity = newComponentCapacity;

        std::memset(componentCount + entityCapacity, 0, (cap - entityCapacity) * sizeof(uint32_t));

        entityCapacity = cap;
    }

    void ensureComponentCapacity(uint32_t entityLocation, uint32_t cap) {
        if (cap <= componentCapacity[entityLocation]) {
            return;
        }
        cap = (cap * 3u) >> 1u;
        uint64_t* newComponents = alloc<uint64_t>(cap);
        std::memcpy(newComponents, entities[entityLocation], componentCapacity[entityLocation] * sizeof(uint64_t));
        free(entities[entityLocation]);
        entities[entityLocation] = newComponents;
        componentCapacity[entityLocation] = cap;
    }

    template <typename T>
    Storage<T>* getStorage() {
        return reinterpret_cast<Storage<T>*>(storages[ComponentMetadata::typeOf<T>()]);
    }

    void componentAdded(uint32_t entityID, uint32_t type, uint32_t componentID) {
        Entity e{entityID, this};
        DynamicArray<ComponentListener>& list = listeners[type];
        for (uint32_t i = 0u; i < list.size(); i++) {
            ComponentListener& l = list[i];
            if (l.onAdded) {
                l.onAdded(l.instance, e, componentID);
            }
        }
    }

    void componentRemoved(uint32_t entityID, uint32_t type, uint32_t componentID) {
        Entity e{entityID, this};
        DynamicArray<ComponentListener>& list = listeners[type];
        for (uint32_t i = 0u; i < list.size(); i++) {
            ComponentListener& l = list[i];
            if (l.onRemoved) {
                l.onRemoved(l.instance, e, componentID);
            }
        }
    }

    template <typename... Ts>
    void invokeAll(DynamicArray<SystemCallback<Ts...>>& callbacks, Ts... args) {
        for (uint32_t i = 0u; i < callbacks.size(); i++) {
            SystemCallback<Ts...>& c = callbacks[i];
            c.func(c.instance, args...);
        }
    }

public:
    ECS(Arena& arena) : fixedDT(0.006), remaining(0.0), entities(nullptr), componentCount(nullptr), componentCapacity(nullptr), entityCount(0u), entityCapacity(0u) {
        uint32_t size = ComponentRegistry::metadata.size();
        storages.ensureCapacity(size);
        listeners.ensureCapacity(size);
        for (uint32_t i = 0u; i < size; i++) {
            const ComponentMetadata& metadata = ComponentRegistry::metadata[i];
            if (metadata.typeId == UINT32_MAX) {
                continue;
            }
            const ComponentReflection& reflection = ComponentRegistry::reflection[i];
            storages.add(reflection.allocateStorage(arena));
            listeners.emplace(1u);
        }
    }

    ~ECS() {
        if (entities) {
            free(entities);
        }
    }

    ECS(const ECS&) = delete;
    ECS& operator=(const ECS&) = delete;

    ECS(ECS&& other) noexcept
        : storages(std::move(other.storages)),
          listeners(std::move(other.listeners)),
          setupCallbacks(std::move(other.setupCallbacks)),
          prePhysicsUpdateCallbacks(std::move(other.prePhysicsUpdateCallbacks)),
          physicsUpdateCallbacks(std::move(other.physicsUpdateCallbacks)),
          postPhysicsUpdateCallbacks(std::move(other.postPhysicsUpdateCallbacks)),
          frameUpdateCallbacks(std::move(other.frameUpdateCallbacks)),
          postFrameUpdateCallbacks(std::move(other.postFrameUpdateCallbacks)),
          entityRegistry(std::move(other.entityRegistry)),
          fixedDT(other.fixedDT), remaining(other.remaining), entities(other.entities),
          componentCount(other.componentCount), componentCapacity(other.componentCapacity),
          entityCount(other.entityCount), entityCapacity(other.entityCapacity) {
        other.entities = nullptr;
        other.componentCount = nullptr;
        other.componentCapacity = nullptr;
        other.entityCount = 0u;
        other.entityCapacity = 0u;
    }

    ECS& operator=(ECS&& other) noexcept {
        if (this != &other) {
            free(entities);
            storages = std::move(other.storages);
            listeners = std::move(other.listeners);
            setupCallbacks = std::move(other.setupCallbacks);
            prePhysicsUpdateCallbacks = std::move(other.prePhysicsUpdateCallbacks);
            physicsUpdateCallbacks = std::move(other.physicsUpdateCallbacks);
            postPhysicsUpdateCallbacks = std::move(other.postPhysicsUpdateCallbacks);
            frameUpdateCallbacks = std::move(other.frameUpdateCallbacks);
            postFrameUpdateCallbacks = std::move(other.postFrameUpdateCallbacks);
            entityRegistry = std::move(other.entityRegistry);
            fixedDT = other.fixedDT;
            remaining = other.remaining;
            entities = other.entities;
            componentCount = other.componentCount;
            componentCapacity = other.componentCapacity;
            entityCount = other.entityCount;
            entityCapacity = other.entityCapacity;
            other.entities = nullptr;
            other.componentCount = nullptr;
            other.componentCapacity = nullptr;
            other.entityCount = 0u;
            other.entityCapacity = 0u;
        }
        return *this;
    }

    template <typename T, typename System, void (System::*OnAdded)(Entity, uint32_t), void (System::*OnRemoved)(Entity, uint32_t)>
    void registerComponentListener(System* system) {
        listeners[ComponentMetadata::typeOf<T>()].emplace(system, &Invoke<Entity, uint32_t>::thunk<System, OnAdded>, &Invoke<Entity, uint32_t>::thunk<System, OnRemoved>);
    }

    template <typename T, void (*OnAdded)(Entity, uint32_t), void (*OnRemoved)(Entity, uint32_t)>
    void registerComponentListener() {
        listeners[ComponentMetadata::typeOf<T>()].emplace(nullptr, &Invoke<Entity, uint32_t>::wrapThunk<OnAdded>, &Invoke<Entity, uint32_t>::wrapThunk<OnRemoved>);
    }

    template <typename System, void (System::*Setup)()>
    void registerSetupCallback(System* system) {
        setupCallbacks.emplace(system, &Invoke<>::thunk<System, Setup>);
    }

    template <void (*Setup)()>
    void registerSetupCallback() {
        setupCallbacks.emplace(nullptr, &Invoke<>::wrapThunk<Setup>);
    }

    template <typename System, void (System::*Update)(double), UpdateOrder Order>
    void registerUpdateCallback(System* system) {
        if constexpr (Order == UpdateOrder::PRE_PHYSICS) {
            prePhysicsUpdateCallbacks.emplace(system, &Invoke<double>::thunk<System, Update>);
        } else if constexpr (Order == UpdateOrder::PHYSICS) {
            physicsUpdateCallbacks.emplace(system, &Invoke<double>::thunk<System, Update>);
        } else if constexpr (Order == UpdateOrder::POST_PHYSICS) {
            postPhysicsUpdateCallbacks.emplace(system, &Invoke<double>::thunk<System, Update>);
        } else if constexpr (Order == UpdateOrder::FRAME) {
            frameUpdateCallbacks.emplace(system, &Invoke<double>::thunk<System, Update>);
        } else if constexpr (Order == UpdateOrder::POST_FRAME) {
            postFrameUpdateCallbacks.emplace(system, &Invoke<double>::thunk<System, Update>);
        }
    }

    template <void (*Update)(double), UpdateOrder Order>
    void registerUpdateCallback() {
        if constexpr (Order == UpdateOrder::PRE_PHYSICS) {
            prePhysicsUpdateCallbacks.emplace(nullptr, &Invoke<double>::wrapThunk<Update>);
        } else if constexpr (Order == UpdateOrder::PHYSICS) {
            physicsUpdateCallbacks.emplace(nullptr, &Invoke<double>::wrapThunk<Update>);
        } else if constexpr (Order == UpdateOrder::POST_PHYSICS) {
            postPhysicsUpdateCallbacks.emplace(nullptr, &Invoke<double>::wrapThunk<Update>);
        } else if constexpr (Order == UpdateOrder::FRAME) {
            frameUpdateCallbacks.emplace(nullptr, &Invoke<double>::wrapThunk<Update>);
        } else if constexpr (Order == UpdateOrder::POST_FRAME) {
            postFrameUpdateCallbacks.emplace(nullptr, &Invoke<double>::wrapThunk<Update>);
        }
    }

    Entity createEntity(const uint32_t initialCapacity = 8u) {
        ensureEntityCapacity(entityCount + 1u);
        entities[entityCount] = alloc<uint64_t>(initialCapacity);
        componentCount[entityCount] = 0u;
        componentCapacity[entityCount] = initialCapacity;
        entityCount++;
        return Entity(*entityRegistry.create(), this);
    }

    void deleteEntity(uint32_t entityID) {
        entityCount--;
        uint32_t loc = entityRegistry.locations[entityID];
        uint32_t count = componentCount[loc];
        uint64_t* components = entities[loc];
        for (uint32_t i = 0u; i < count; i++) {
            uint64_t component = components[0u];
            reflectRemoveComponent(ECS::extractComponentType(component), entityID, ECS::extractComponentID(component));
        }
        free(components);
        if (entityRegistry.remove(entityID, loc)) {
            entities[loc] = entities[entityCount];
            componentCount[loc] = componentCount[entityCount];
            componentCapacity[loc] = componentCapacity[entityCount];
        }
    }

    template <typename T>
    uint32_t addComponent(uint32_t entityID, T&& component) {
        using ComponentType = std::remove_cvref_t<T>;
        static uint32_t type = ComponentMetadata::typeOf<ComponentType>();
        static uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
        Storage<ComponentType>* storage = getStorage<ComponentType>();
        uint32_t location = entityRegistry[entityID];
        uint32_t idx = componentCount[location]++;
        ensureComponentCapacity(location, componentCount[location]);
        uint32_t componentID = storage->add(std::move(component), entityID);
        entities[location][idx] = componentType | static_cast<uint64_t>(componentID);
        componentAdded(entityID, type, componentID);
        return componentID;
    }

    template <typename T, T (*Create)()>
    uint32_t createAndAddComponent(uint32_t entityID) {
        return addComponent(entityID, Create());
    }

    inline uint32_t reflectCreateAndAddComponent(uint32_t type, uint32_t entityID) {
        return ComponentRegistry::reflection[type].createAndAddComponent(this, entityID);
    }

    template <typename T>
    bool setComponent(uint32_t entityID, T&& component) {
        using ComponentType = std::remove_cvref_t<T>;
        static uint32_t type = ComponentMetadata::typeOf<ComponentType>();
        static uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
        Storage<T>* storage = getStorage<ComponentType>();
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        for (uint32_t i = 0u; i < size; i++) {
            if ((entity[i] & TYPE_MASK) == componentType) {
                storage->set(static_cast<uint32_t>(entity[i] & ID_MASK), std::move(component));
                return true;
            }
        }
        return false;
    }

    template <typename T>
    void removeComponent(uint32_t entityID) {
        static uint32_t type = ComponentMetadata::typeOf<T>();
        static uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
        Storage<T>* storage = getStorage<T>();
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        for (uint32_t i = 0u; i < size; i++) {
            if ((entity[i] & TYPE_MASK) == componentType) {
                uint32_t componentID = static_cast<uint32_t>(entity[i] & ID_MASK);
                componentRemoved(entityID, type, componentID);
                storage->remove(componentID);
                entity[i] = entity[--componentCount[location]];
                break;
            }
        }
    }

    inline void reflectRemoveComponent(uint32_t type, uint32_t entityID) {
        ComponentRegistry::reflection[type].removeComponent(this, entityID);
    }

    template <typename T>
    void removeComponent(uint32_t entityID, uint32_t componentID) {
        static uint32_t type = ComponentMetadata::typeOf<T>();
        Storage<T>* storage = getStorage<T>();
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        for (uint32_t i = 0u; i < size; i++) {
            if (static_cast<uint32_t>(entity[i] & ID_MASK) == componentID) {
                componentRemoved(entityID, type, componentID);
                storage->remove(componentID);
                entity[i] = entity[--componentCount[location]];
                break;
            }
        }
    }

    inline void reflectRemoveComponent(uint32_t type, uint32_t entityID, uint32_t componentID) {
        ComponentRegistry::reflection[type].removeComponentByID(this, entityID, componentID);
    }

    template <typename T>
    bool getComponent(uint32_t entityID, T& out) {
        static uint32_t type = ComponentMetadata::typeOf<T>();
        static uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
        Storage<T>* storage = getStorage<T>();
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        for (uint32_t i = 0u; i < size; i++) {
            if ((entity[i] & TYPE_MASK) == componentType) {
                out = storage->get(static_cast<uint32_t>(entity[i] & ID_MASK));
                return true;
            }
        }
        return false;
    }

    template <typename T>
    T* getComponentPtr(uint32_t entityID) {
        Storage<T>* storage = getStorage<T>();
        using ReturnT = decltype(storage->get(0));
        if constexpr (std::is_reference_v<ReturnT>) {
            static uint32_t type = ComponentMetadata::typeOf<T>();
            static uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
            uint32_t location = entityRegistry[entityID];
            uint64_t* entity = entities[location];
            uint32_t size = componentCount[location];
            for (uint32_t i = 0u; i < size; i++) {
                if ((entity[i] & TYPE_MASK) == componentType) {
                    return &storage->get(static_cast<uint32_t>(entity[i] & ID_MASK));
                }
            }
        }
        return nullptr;
    }

    inline void* reflectGetComponentPtr(uint32_t type, uint32_t entityID) {
        return ComponentRegistry::reflection[type].getComponentPtr(this, entityID);
    }

    template <typename T>
    uint32_t getComponentCount(uint32_t entityID) {
        static uint64_t componentType = static_cast<uint64_t>(ComponentMetadata::typeOf<T>()) << TYPE_SHIFT;
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        uint32_t count = 0u;
        for (uint32_t i = 0u; i < size; i++) {
            if ((entity[i] & TYPE_MASK) == componentType) {
                count++;
            }
        }
        return count;
    }

    uint32_t reflectGetComponentCount(uint32_t type, uint32_t entityID) {
        uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        uint32_t count = 0u;
        for (uint32_t i = 0u; i < size; i++) {
            if ((entity[i] & TYPE_MASK) == componentType) {
                count++;
            }
        }
        return count;
    }

    template <typename T>
    uint32_t getComponents(uint32_t entityID, T* const ptr) {
        static uint32_t type = ComponentMetadata::typeOf<T>();
        static uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
        Storage<T>* storage = getStorage<T>();
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        uint32_t idx = 0u;
        for (uint32_t i = 0u; i < size; i++) {
            if ((entity[i] & TYPE_MASK) == componentType) {
                ptr[idx++] = storage->get(static_cast<uint32_t>(entity[i] & ID_MASK));
            }
        }
        return idx;
    }

    template <typename T>
    bool getComponentID(uint32_t entityID, uint32_t& componentID) {
        static uint32_t type = ComponentMetadata::typeOf<T>();
        static uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        for (uint32_t i = 0u; i < size; i++) {
            if ((entity[i] & TYPE_MASK) == componentType) {
                componentID = static_cast<uint32_t>(entity[i] & ID_MASK);
                return true;
            }
        }
        return false;
    }

    bool reflectGetComponentID(uint32_t type, uint32_t entityID, uint32_t& componentID) {
        uint64_t componentType = static_cast<uint64_t>(type) << TYPE_SHIFT;
        uint32_t location = entityRegistry[entityID];
        uint64_t* entity = entities[location];
        uint32_t size = componentCount[location];
        for (uint32_t i = 0u; i < size; i++) {
            if ((entity[i] & TYPE_MASK) == componentType) {
                componentID = static_cast<uint32_t>(entity[i] & ID_MASK);
                return true;
            }
        }
        return false;
    }

    template <typename T>
    bool isComponentValid(uint32_t componentID) {
        return getStorage<T>()->valid(componentID);
    }

    inline bool reflectIsComponentValid(uint32_t type, uint32_t componentID) {
        return ComponentRegistry::reflection[type].isComponentValid(this, componentID);
    }

    template <typename T>
    T* getPtr(uint32_t componentID) {
        Storage<T>* storage = getStorage<T>();
        using ReturnT = decltype(storage->get(0));
        if constexpr (std::is_reference_v<ReturnT>) {
            return &storage->get(componentID);
        } else {
            return nullptr;
        }
    }

    inline void* reflectGetPtr(uint32_t type, uint32_t componentID) {
        return ComponentRegistry::reflection[type].getPtr(this, componentID);
    }

    template <typename T>
    T read(uint32_t componentID) {
        return getStorage<T>()->get(componentID);
    }

    template <typename T>
    inline void read(uint32_t componentID, void* dst) {
        T component = read<T>(componentID);
        std::memcpy(dst, &component, sizeof(T));
    }

    inline void reflectRead(uint32_t type, uint32_t componentID, void* dst) {
        ComponentRegistry::reflection[type].read(this, componentID, dst);
    }

    template <typename T>
    void write(uint32_t componentID, T&& component) {
        getStorage<T>()->set(componentID, std::forward<T>(component));
    }

    template <typename T>
    inline void write(uint32_t componentID, void* src) {
        alignas(T) uint8_t component[sizeof(T)];
        std::memcpy(component, src, sizeof(T));
        write<T>(componentID, std::forward<T>(*reinterpret_cast<T*>(component)));
    }

    inline void reflectWrite(uint32_t type, uint32_t componentID, void* src) {
        ComponentRegistry::reflection[type].write(this, componentID, src);
    }

    template <typename T>
    Storage<T>& storage() {
        return *getStorage<T>();
    }

    template <typename... Ts>
    ECSView<Ts...> view() {
        uint32_t minSize = UINT32_MAX;
        DynamicArray<uint32_t>* entitySet = nullptr;
        ((getStorage<Ts>()->entitySet.size() < minSize ? (minSize = getStorage<Ts>()->entitySet.size(), entitySet = &getStorage<Ts>()->entitySet) : 0), ...);
        return ECSView<Ts...>(this, entitySet);
    }

    void* reflectGetStorage(uint32_t type) {
        return storages[type];
    }

    void setup() {
        invokeAll<>(setupCallbacks);
    }

    void update(double dt) {
        invokeAll<double>(prePhysicsUpdateCallbacks, dt);
        remaining += dt;
        uint64_t start = Time::nanoTime();
        while (remaining >= fixedDT) {
            invokeAll<double>(physicsUpdateCallbacks, fixedDT);
            remaining -= fixedDT;
            if (Time::nanoTime() - start > 3000000ull) {
                remaining = 0.0;
                break;
            }
        }
        invokeAll<double>(postPhysicsUpdateCallbacks, dt);
        invokeAll<double>(frameUpdateCallbacks, dt);
        invokeAll<double>(postFrameUpdateCallbacks, dt);
    }

    void setPhysicsDT(double dt) {
        fixedDT = dt;
    }

    inline uint32_t getComponentCountRaw(uint32_t entityID) {
        return componentCount[entityRegistry[entityID]];
    }

    inline uint64_t* getComponentsRaw(uint32_t entityID) {
        return entities[entityRegistry[entityID]];
    }

    inline static uint32_t extractComponentType(uint64_t component) {
        return static_cast<uint32_t>((component & TYPE_MASK) >> TYPE_SHIFT);
    }

    inline static uint32_t extractComponentID(uint64_t component) {
        return static_cast<uint32_t>(component & ID_MASK);
    }
};

template <typename T>
inline uint32_t Entity::addComponent(T&& component) {
    return ecs->addComponent(entityID, std::move(component));
}

template <typename T>
inline bool Entity::setComponent(T&& component) {
    return ecs->setComponent(entityID, std::move(component));
}

template <typename T>
inline void Entity::removeComponent() {
    return ecs->removeComponent<T>(entityID);
}

template <typename T>
inline bool Entity::getComponent(T& out) {
    return ecs->getComponent<T>(entityID, out);
}

template <typename T>
inline T* Entity::getComponentPtr() {
    return ecs->getComponentPtr<T>(entityID);
}

template <typename T>
inline uint32_t Entity::getComponentCount() {
    return ecs->getComponentCount<T>(entityID);
}

template <typename T>
inline uint32_t Entity::getComponents(T* const ptr) {
    return ecs->getComponents<T>(entityID, ptr);
}

template <typename... Ts>
template <size_t... Is>
inline bool ECSViewIterator<Ts...>::findComponents(uint32_t entityID, std::index_sequence<Is...>) {
    bool found = true;
    ((found = found && ecs->getComponentID<Ts>(entityID, componentIDs[Is])), ...);
    return found;
}

template <typename... Ts>
template <size_t... Is>
inline ECSViewIterator<Ts...>::ElementType ECSViewIterator<Ts...>::dereference(std::index_sequence<Is...>) {
    uint32_t entityID = (*entitySet)[index];
    return ElementType(entityID, ComponentView<Ts>(&ecs->storage<Ts>(), componentIDs[Is])...);
}

template <typename... Ts>
ECSViewIterator<Ts...> ECSView<Ts...>::begin() {
    return ECSViewIterator<Ts...>(ecs, entitySet);
}

template <typename T, T (*Create)()>
inline void ComponentRegistry::registerComponentType() {
    ComponentMetadata meta = ComponentMetadata::get<T>();
    while (meta.typeId >= metadata.size()) {
        metadata.add(ComponentMetadata::invalid());
        reflection.emplace();
    }
    metadata[meta.typeId] = meta;
    reflection[meta.typeId] = ComponentReflection{
        [](Arena& arena) { return reinterpret_cast<void*>(&arena.emplace<Storage<T>>()); },
        &Invoke<uint32_t>::thunkReturn<ECS, uint32_t, &ECS::createAndAddComponent<T, Create>>,
        &Invoke<uint32_t>::thunk<ECS, &ECS::removeComponent<T>>,
        &Invoke<uint32_t, uint32_t>::thunk<ECS, &ECS::removeComponent<T>>,
        reinterpret_cast<void* (*) (void*, uint32_t)>(&Invoke<uint32_t>::thunkReturn<ECS, T*, &ECS::getComponentPtr<T>>),
        &Invoke<uint32_t>::thunkReturn<ECS, bool, &ECS::isComponentValid<T>>,
        reinterpret_cast<void* (*) (void*, uint32_t)>(&Invoke<uint32_t>::thunkReturn<ECS, T*, &ECS::getPtr<T>>),
        &Invoke<uint32_t, void*>::thunk<ECS, &ECS::read<T>>,
        &Invoke<uint32_t, void*>::thunk<ECS, &ECS::write<T>>,
    };
}

#endif

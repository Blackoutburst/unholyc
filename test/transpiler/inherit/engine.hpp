// A tiny "C++ game engine": the UHC scenes in this test derive from these classes.
#pragma once
#include <stdio.h>
#include <string.h>

namespace eng {

class Scene {
public:
    Scene(const char* name) { strncpy(this->name, name, sizeof this->name - 1); }
    virtual ~Scene() { destroyed++; }
    virtual void load() { loaded = true; }
    virtual void update(float dt) { time += dt; }
    virtual int draw() const = 0;
    const char* getName() const { return name; }
    float time = 0;
    bool loaded = false;
    static inline int destroyed = 0;
protected:
    int frame = 0;
private:
    char name[32] = {};
};

template<typename T>
class Component {
public:
    T value{};
    virtual T get() const { return value; }
    virtual ~Component() = default;
};

class Engine {
public:
    Scene* scenes[8] = {};
    int count = 0;
    void add(Scene* s) { s->load(); scenes[count++] = s; }
    void tick(float dt) { for (int i = 0; i < count; i++) scenes[i]->update(dt); }
    int render() const { int n = 0; for (int i = 0; i < count; i++) n += scenes[i]->draw(); return n; }
};

}

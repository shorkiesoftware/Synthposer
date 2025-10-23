#pragma once

#include "utilities.h"
#include <math.h>

#define HALF_PI     1.570796326794896619231321691639
#define PI          3.141592653589793238462643383279
#define TAU         6.283185307179586476925286766559
#define TAU_INV     0.159154943091895335768883763372
#define E           2.718281828459045235360287471352
#define LOG_2_E     1.442695040888963407359924681001

union Vector2 {
    float v[2];
    struct {
        f32 x;
        f32 y;
    };
    Vector2(){}
    Vector2(f32 a): x(a), y(a){}
    Vector2(f32 x, f32 y): x(x), y(y){}
    
    void operator=(Vector2 a){
        x = a.x;
        y = a.y;
    }

    void operator*=(Vector2 a){
        x *= a.x;
        y *= a.y;
    }

    void operator+=(Vector2 a){
        x += a.x;
        y += a.y;
    }

    void operator-=(Vector2 a){
        x -= a.x;
        y -= a.y;
    }
};

static Vector2 operator/(Vector2 a, Vector2 b){
    return Vector2(a.x / b.x, a.y / b.y);
} 

static f32 absoluteValue(f32 f){
    *(u32*)&f &= 0x7FFFFFFF;
    return f;
}

static f32 clamp(f32 v, f32 min, f32 max){
    if(v < min) return min;
    if(v > max) return max;
    return v;
}

static f32 map(f32 v, f32 minA, f32 maxA, f32 minB, f32 maxB){
    f32 pct = (v - minA) / (maxA - minA);
    return (pct * (maxB - minB)) + minB;
} 

static bool inBounds(Vector2 p, f32 x, f32 y, f32 w, f32 h){
    return p.x > x && p.x < x + w && p.y > y && p.y < y + h;
}
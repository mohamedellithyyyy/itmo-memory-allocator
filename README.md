# ITMO Memory Allocator

A custom memory allocator implemented in **C**, using Linux memory management mechanisms.

Developed as part of the Programming Languages course at **ITMO University**.

## Overview

A simplified implementation of dynamic memory allocation, similar to the standard C functions `malloc` and `free`.

The allocator manages memory regions using `mmap` and `munmap`, organizing allocated memory into linked blocks.

## Key Features

- Memory allocation and deallocation.
- 16-byte memory alignment.
- Splitting large free blocks.
- Merging adjacent free blocks.
- Heap expansion using `mmap`.
- Memory cleanup using `munmap`.

## Technologies

- C
- Linux System Calls (`mmap`, `munmap`)
- Virtual Memory Management
- CMake

## Original Assignment

The original assignment was provided by ITMO University in Russian.

### Задание

- Реализуйте аллокатор, используя заготовку в репозитории.
- Придумайте тесты, показывающие работу аллокатора в важных случаях.
- Разберитесь с тем, как написан `Makefile` и исправьте его так, чтобы в итоговый код включался скомпилированный `main.c`.

## Context

Individual academic project developed at **ITMO University**, Saint Petersburg, Russia.

**Focus:** Systems Programming · Memory Management · C Programming
# Versione minima di CMake richiesta per leggere questo file.
cmake_minimum_required(VERSION 3.21)
# Nome del progetto e linguaggio usato (solo C++).
project(slic_openmp LANGUAGES CXX)

# Standard C++ da usare: C++17 (serve per std::clamp).
set(CMAKE_CXX_STANDARD 17)
# Se il compilatore non supporta C++17 la configurazione fallisce, invece di ripiegare su uno standard più vecchio.
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Se non è stato scelto un profilo (Debug/Release), usa Release (ottimizzato).
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Cerca OpenMP nel sistema; REQUIRED = errore se non lo trova.
# Non lo usa ancora la versione sequenziale: servirà a quelle parallele.
find_package(OpenMP REQUIRED)

# Crea l'eseguibile "slic" a partire dai due file sorgente .cpp (gli header non vanno elencati).
add_executable(slic src/main.cpp src/slic.cpp)
# Cartella in cui il compilatore cerca slic.hpp (PRIVATE = vale solo per questo eseguibile).
target_include_directories(slic PRIVATE src)
# Cartella delle librerie esterne; SYSTEM fa sì che i warning di stb vengano ignorati.
target_include_directories(slic SYSTEM PRIVATE third_party)
# Collega OpenMP all'eseguibile (aggiunge flag di compilazione e librerie).
target_link_libraries(slic PRIVATE OpenMP::OpenMP_CXX)
# Opzioni di compilazione:
#   -O3                    ottimizzazione massima (include la vettorizzazione automatica)
#   -g                     informazioni di debug, utili al profiler
#   -Wall -Wextra          più avvisi del compilatore
#   -fno-omit-frame-pointer mantiene il frame pointer, così i profiler ricostruiscono le chiamate
#   -fno-math-errno        sqrt non imposta errno: permette di vettorizzarla
target_compile_options(slic PRIVATE -O3 -g -Wall -Wextra -fno-omit-frame-pointer -fno-math-errno)
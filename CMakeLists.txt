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

# Su Mac con chip Apple, Homebrew installa le librerie in /opt/homebrew: lo aggiungiamo ai
# percorsi di ricerca, così CMake trova SDL2 senza altre opzioni.
if(APPLE AND EXISTS /opt/homebrew)
    list(APPEND CMAKE_PREFIX_PATH /opt/homebrew)
endif()

# Cerca OpenMP nel sistema; REQUIRED = errore se non lo trova.
# Non lo usa ancora la versione sequenziale: servirà a quelle parallele.
find_package(OpenMP REQUIRED)
# Cerca SDL2 (libreria per la finestra). QUIET = niente errore se manca: è opzionale.
find_package(SDL2 QUIET)

# Crea l'eseguibile "slic" a partire dai file sorgente .cpp (gli header non vanno elencati).
add_executable(slic src/main.cpp src/slic.cpp src/viewer.cpp)
# Cartella in cui il compilatore cerca gli header del progetto (PRIVATE = vale solo per questo eseguibile).
target_include_directories(slic PRIVATE src)
# Cartella delle librerie esterne; SYSTEM fa sì che i warning di stb vengano ignorati.
target_include_directories(slic SYSTEM PRIVATE third_party)
# Collega OpenMP all'eseguibile (aggiunge flag di compilazione e librerie).
target_link_libraries(slic PRIVATE OpenMP::OpenMP_CXX)

# Percorso assoluto della cartella images/ del progetto, passato al programma come costante:
# così si può scrivere solo il nome del file invece del percorso completo.
target_compile_definitions(slic PRIVATE SLIC_IMAGE_DIR="${CMAKE_SOURCE_DIR}/images")

# Visualizzazione a finestra: si abilita solo se SDL2 è stata trovata.
if(SDL2_FOUND)
    # Con le versioni recenti di SDL2 esiste il target SDL2::SDL2, che porta con sé include e librerie.
    if(TARGET SDL2::SDL2)
        target_link_libraries(slic PRIVATE SDL2::SDL2)
    else()
        # Versioni più vecchie: si usano le variabili classiche.
        target_include_directories(slic PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(slic PRIVATE ${SDL2_LIBRARIES})
    endif()
    # Questa definizione fa compilare in viewer.cpp la versione con la finestra.
    target_compile_definitions(slic PRIVATE SLIC_HAS_VIEWER)
    message(STATUS "SDL2 trovata: l'opzione --show e' disponibile")
else()
    message(STATUS "SDL2 non trovata: --show non sara' disponibile (brew install sdl2)")
endif()

# Opzioni di compilazione:
#   -O3                    ottimizzazione massima (include la vettorizzazione automatica)
#   -g                     informazioni di debug, utili al profiler
#   -Wall -Wextra          più avvisi del compilatore
#   -fno-omit-frame-pointer mantiene il frame pointer, così i profiler ricostruiscono le chiamate
#   -fno-math-errno        sqrt non imposta errno: permette di vettorizzarla
target_compile_options(slic PRIVATE -O3 -g -Wall -Wextra -fno-omit-frame-pointer -fno-math-errno)
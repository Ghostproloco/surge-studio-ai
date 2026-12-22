// Trabajos en segundo plano: uno que se rompe no se lleva por delante a los demás ni deja nada marcado «en marcha».
#include <new>
#include <stdexcept>
#include <thread>

#include "services/jobs/job_manager.h"
#include "services/util/failure.h"
#include "test_framework.h"

using namespace surge;

static void untilIdle(JobManager& jobs) {
    for (int i = 0; i < 2000 && jobs.busy(); ++i) {
        jobs.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

TEST(trabajo_roto_se_cuenta_y_los_demas_siguen) {
    JobManager jobs;
    std::vector<std::string> told, undone;
    int done = 0;
    jobs.onFailure = [&](const std::string& label, const std::string& why) { told.push_back(label + ": " + why); };
    const auto broken = [](auto what) {
        return [what](Job&) -> std::function<void()> { throw what; };
    };
    jobs.submit("Uno", [&](Job&) { return [&] { ++done; }; });
    jobs.submit("Dos", broken(std::bad_alloc()), [&](const std::string& why) { undone.push_back(why); });
    jobs.submit("Tres", broken(std::runtime_error("se acabó")), [&](const std::string& why) { undone.push_back(why); });
    jobs.submit("Cuatro", broken(7), [&](const std::string&) { throw std::runtime_error("también lo de recoger"); });
    // El trabajo va bien y falla lo que se hace después, en la interfaz.
    jobs.submit("Cinco", [](Job&) { return [] { throw std::runtime_error("al final"); }; }, [&](const std::string& why) { undone.push_back(why); });
    jobs.submit("Seis", [&](Job&) { return [&] { ++done; }; });
    untilIdle(jobs);
    CHECK((done) == (2));
    CHECK((told.size()) == (size_t(4)));
    CHECK((undone.size()) == (size_t(3)));
    bool memory = false, text = false;
    for (const std::string& t : told) {
        memory = memory || t.find("Dos: ") == 0;
        text = text || t.find("se acabó") != std::string::npos;
    }
    CHECK(memory && text);
}

TEST(trabajo_cancelado_que_se_rompe_no_molesta) {
    JobManager jobs;
    int told = 0, undone = 0;
    jobs.onFailure = [&](const std::string&, const std::string&) { ++told; };
    jobs.submit("Largo", [](Job& job) -> std::function<void()> {
        while (!job.cancel.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        throw std::runtime_error("a medias");
    }, [&](const std::string&) { ++undone; });
    jobs.cancelAll();
    untilIdle(jobs);
    CHECK((told) == (0));    // ya no le importa a nadie
    CHECK((undone) == (1));  // pero la marca de «en marcha» se quita
}

TEST(trabajo_a_pasos) {
    JobManager jobs;
    int steps = 0, done = 0, failed = 0;
    double seen = -1;
    const auto count = [&](Job& job) {
        job.progress = ++steps / 50.0;
        return steps < 50;
    };
    jobs.submitSteps("A pasos", count, [&] { ++done; });
    untilIdle(jobs);
    CHECK((steps) == (50));
    CHECK((done) == (1));
    // Se para donde diga el propio trabajo.
    jobs.submitSteps("Sin fin", [&](Job& job) {
        seen = job.progress;
        job.progress = 0.5;
        return !job.cancel.load();
    }, [&] { ++done; });
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    jobs.cancelAll();
    untilIdle(jobs);
    CHECK((done) == (2) && seen >= 0);
    // Y si un paso se rompe, se recoge.
    int at = 0;
    jobs.submitSteps("Se rompe", [&](Job&) -> bool {
        if (++at == 3) throw std::bad_alloc();
        return true;
    }, [&] { ++done; }, [&](const std::string&) { ++failed; });
    untilIdle(jobs);
    CHECK((done) == (2) && failed == 1 && at == 3);
}

TEST(un_fallo_contado_en_palabras) {
    CHECK(attempt([] {}).empty());
    const std::string memory = attempt([] { throw std::bad_alloc(); }), other = attempt([] { throw std::runtime_error("algo raro"); });
    CHECK(memory.find("memoria") != std::string::npos);
    CHECK(other.find("algo raro") != std::string::npos);
    CHECK(!attempt([] { throw 5; }).empty());
    for (const std::string& s : {memory, other}) CHECK(s.back() == '.');
    keepSpareMemory();
    CHECK(attempt([] {
        std::vector<std::vector<char>> all;
        for (;;) all.emplace_back(size_t(1) << 60);
    }) != "");
}

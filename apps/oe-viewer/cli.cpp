#include "session.hpp"

#include <vector>

int main(int argc, char** argv) {
    oe::viewer::Session session;
    return oe::viewer::run(std::vector<std::string>(argv + 1, argv + argc), session);
}

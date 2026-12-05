#pragma once
// Pictures for the tutorials, made by the commands themselves: a small flat world of its own where each picture's
// command runs for real (as you would type it, standing a few blocks south of `there` and looking at it), and what
// it made is kept as cells to draw (gfx Renderer::drawCellsIcon), with the areas and places the line names as lines
// over them. `setup => line` keeps a picture before the line ran as well as after. `blocks` makes each block a list
// names (texture, model, mix, turn...) and keeps what it became. Nothing here touches the world you play in.
//
// Runs a little every frame (update), on the main thread; the world it uses is made when a picture is first asked
// for and let go once every picture asked for is made (what they show stays).
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "core/math.h"

class Registry;
class World;
namespace cmd { class CommandHost; }

struct ScenePicture {
  enum State { QUEUED, RUNNING, DONE, FAILED };
  State state = QUEUED;
  bool blocks = false;  // a row of blocks (states, labels) rather than a scene
  bool twoPictures = false;
  // cells relative to the picture's middle (each within -16..15 on every axis): before the line (two pictures) and after
  std::vector<std::pair<ivec3, uint32_t>> before, after;
  struct Line {
    std::vector<vec3> pts;  // pairs of points, in the cells' frame (voxels)
    int area = -1;          // the area's number in the line (its colour); -1 a place, -2 the selection, -3 where a result goes
  };
  std::vector<Line> lines;
  std::vector<uint32_t> states;  // blocks: what each one became
  std::vector<std::string> labels;
  std::string error;  // FAILED: what went wrong (what the command said)
  std::string said;   // what the line said when it ran ("Filled 27 blocks")
};

class SceneMaker {
 public:
  // dir: where the little world may keep its chunks (emptied first and when it is let go)
  SceneMaker(Registry& reg, std::string dir);
  ~SceneMaker();
  // a picture: kind "scene" (a line, or setup => line) or "blocks" (block names separated by ;). The same text gives
  // the same picture (made once).
  int request(const std::string& kind, const std::string& text);
  const ScenePicture* get(int id) const;
  // carry on for up to budgetMs (each frame)
  void update(double budgetMs);
  bool idle() const;  // every picture asked for is made (or failed)
  int size() const { return (int)pics_.size(); }

 private:
  struct Env;
  struct Job;
  Registry& reg_;
  std::string dir_;
  std::vector<ScenePicture> pics_;
  std::vector<std::pair<std::string, std::string>> asked_;  // (kind, text) of each picture
  std::map<std::string, int> byKey_;
  std::deque<int> queue_;
  std::unique_ptr<World> world_;
  std::unique_ptr<Env> env_;
  std::unique_ptr<cmd::CommandHost> host_;
  std::unique_ptr<Job> job_;
  int ground_ = 0;  // the top of the flat ground (cells above it are air; found with the first picture)
  int nextSite_ = 0;
  void open();
  void close();
  bool step();  // false: waiting
};

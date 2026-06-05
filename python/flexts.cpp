#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <vector>
#include <string>
#include <stdexcept>

extern "C" {
#include "../indexer/indexer.h"
#include "../demuxer/demuxer.h"
}

namespace py = pybind11;

struct PyIndexEntry {
    uint64_t file_offset;
    uint64_t file_end;
    size_t   pes_size;
    int64_t  pts;
    int      content_type;
    int      frame_type;
    int      nalu_count;
};

struct PyPidIndex {
    uint16_t    pid;
    uint8_t     stream_type;
    std::vector<PyIndexEntry> entries;
};

class PyTsIndex {
public:
    PyTsIndex() : idx_(nullptr) {}
    ~PyTsIndex() { if (idx_) indexer_free(idx_); }

    /* Move only — no copying */
    PyTsIndex(PyTsIndex &&other) noexcept : idx_(other.idx_) { other.idx_ = nullptr; }
    PyTsIndex &operator=(PyTsIndex &&other) noexcept {
        if (this != &other) { if (idx_) indexer_free(idx_); idx_ = other.idx_; other.idx_ = nullptr; }
        return *this;
    }
    PyTsIndex(const PyTsIndex &) = delete;
    PyTsIndex &operator=(const PyTsIndex &) = delete;

    static PyTsIndex build(const std::string &path) {
        PyTsIndex obj;
        obj.idx_ = indexer_build(path.c_str());
        if (!obj.idx_)
            throw std::runtime_error("Failed to build index for: " + path);
        return obj;
    }

    static PyTsIndex load(const std::string &path) {
        PyTsIndex obj;
        obj.idx_ = indexer_load(path.c_str());
        if (!obj.idx_)
            throw std::runtime_error("Failed to load index: " + path);
        return obj;
    }

    int save(const std::string &path) const {
        if (!idx_) throw std::runtime_error("No index loaded");
        return indexer_save(idx_, path.c_str());
    }

    uint64_t file_size() const { return idx_ ? idx_->file_size : 0; }
    uint64_t total_packets() const { return idx_ ? idx_->total_packets : 0; }
    int pid_count() const { return idx_ ? idx_->pid_count : 0; }

    std::vector<uint16_t> pids() const {
        std::vector<uint16_t> result;
        if (idx_) {
            for (int i = 0; i < idx_->pid_count; i++)
                result.push_back(idx_->pids[i].pid);
        }
        return result;
    }

    PyPidIndex get_pid(uint16_t pid) const {
        if (!idx_) throw std::runtime_error("No index loaded");
        for (int i = 0; i < idx_->pid_count; i++) {
            if (idx_->pids[i].pid == pid) {
                PyPidIndex p;
                p.pid = pid;
                p.stream_type = idx_->pids[i].stream_type;
                p.entries.reserve(idx_->pids[i].count);
                for (int j = 0; j < idx_->pids[i].count; j++) {
                    const index_entry_t &e = idx_->pids[i].entries[j];
                    p.entries.push_back({
                        e.file_offset, e.file_end, e.pes_size,
                        e.pts, (int)e.content_type, (int)e.frame_type,
                        e.nalu_count
                    });
                }
                return p;
            }
        }
        throw std::runtime_error("PID not found in index");
    }

    int entry_count(uint16_t pid) const {
        if (!idx_) return 0;
        for (int i = 0; i < idx_->pid_count; i++) {
            if (idx_->pids[i].pid == pid)
                return idx_->pids[i].count;
        }
        return 0;
    }

    PyIndexEntry get_entry(uint16_t pid, int seq) const {
        if (!idx_) throw std::runtime_error("No index loaded");
        for (int i = 0; i < idx_->pid_count; i++) {
            if (idx_->pids[i].pid != pid) continue;
            if (seq < 0 || seq >= idx_->pids[i].count)
                throw std::out_of_range("Entry index out of range");
            const index_entry_t &e = idx_->pids[i].entries[seq];
            return { e.file_offset, e.file_end, e.pes_size,
                     e.pts, (int)e.content_type, (int)e.frame_type,
                     e.nalu_count };
        }
        throw std::runtime_error("PID not found in index");
    }

    /* Find all complete I-frame indices (nalu_count > 1) for a PID */
    std::vector<int> complete_iframes(uint16_t pid) const {
        std::vector<int> result;
        if (!idx_) return result;
        for (int i = 0; i < idx_->pid_count; i++) {
            if (idx_->pids[i].pid != pid) continue;
            for (int j = 0; j < idx_->pids[i].count; j++) {
                const index_entry_t &e = idx_->pids[i].entries[j];
                if (e.frame_type == PES_FRAME_I && e.nalu_count > 1)
                    result.push_back(j);
            }
            break;
        }
        return result;
    }

private:
    ts_index_t *idx_;
};

PYBIND11_MODULE(flexts, m) {
    m.doc() = "MPEG-TS index library";

    py::class_<PyIndexEntry>(m, "IndexEntry")
        .def_readonly("file_offset", &PyIndexEntry::file_offset)
        .def_readonly("file_end", &PyIndexEntry::file_end)
        .def_readonly("pes_size", &PyIndexEntry::pes_size)
        .def_readonly("pts", &PyIndexEntry::pts)
        .def_readonly("content_type", &PyIndexEntry::content_type)
        .def_readonly("frame_type", &PyIndexEntry::frame_type)
        .def_readonly("nalu_count", &PyIndexEntry::nalu_count)
        .def_property_readonly("pts_seconds", [](const PyIndexEntry &e) {
            return e.pts >= 0 ? e.pts / 90000.0 : -1.0;
        })
        .def("__repr__", [](const PyIndexEntry &e) {
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "<IndexEntry offset=%lu size=%zu pts=%.3f frame=%s>",
                     (unsigned long)e.file_offset, e.pes_size,
                     e.pts >= 0 ? e.pts / 90000.0 : -1.0,
                     e.frame_type == 1 ? "I" : e.frame_type == 2 ? "Delta" : "?");
            return std::string(buf);
        });

    py::class_<PyPidIndex>(m, "PidIndex")
        .def_readonly("pid", &PyPidIndex::pid)
        .def_readonly("stream_type", &PyPidIndex::stream_type)
        .def_readonly("entries", &PyPidIndex::entries)
        .def("__len__", [](const PyPidIndex &p) { return p.entries.size(); });

    py::class_<PyTsIndex>(m, "TsIndex")
        .def_static("build", &PyTsIndex::build, py::arg("path"),
                     "Build an index by scanning a TS file")
        .def_static("load", &PyTsIndex::load, py::arg("path"),
                     "Load a previously saved index file")
        .def("save", &PyTsIndex::save, py::arg("path"),
             "Save the index to a file")
        .def_property_readonly("file_size", &PyTsIndex::file_size)
        .def_property_readonly("total_packets", &PyTsIndex::total_packets)
        .def_property_readonly("pid_count", &PyTsIndex::pid_count)
        .def("pids", &PyTsIndex::pids, "List all indexed PIDs")
        .def("get_pid", &PyTsIndex::get_pid, py::arg("pid"),
             "Get full PID index with all entries")
        .def("entry_count", &PyTsIndex::entry_count, py::arg("pid"))
        .def("get_entry", &PyTsIndex::get_entry,
             py::arg("pid"), py::arg("seq"),
             "Get a single index entry by PID and sequence number")
        .def("complete_iframes", &PyTsIndex::complete_iframes,
             py::arg("pid"),
             "Get indices of all complete I-frames (with VPS/SPS/PPS)");

    /* Constants */
    m.attr("FRAME_UNKNOWN") = (int)PES_FRAME_UNKNOWN;
    m.attr("FRAME_I") = (int)PES_FRAME_I;
    m.attr("FRAME_DELTA") = (int)PES_FRAME_DELTA;
}

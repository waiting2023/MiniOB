/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Wangyunlai on 2023/06/25.
//

#include "net/plain_communicator.h"
#include <string>
#include "common/io/io.h"
#include "common/log/log.h"
#include "event/session_event.h"
#include "net/buffered_writer.h"
#include "session/session.h"
#include "sql/expr/tuple.h"

PlainCommunicator::PlainCommunicator()
{
  send_message_delimiter_.assign(1, '\0');
  debug_message_prefix_.resize(2);
  debug_message_prefix_[0] = '#';
  debug_message_prefix_[1] = ' ';
}

RC PlainCommunicator::read_event(SessionEvent *&event)
{
  RC rc = RC::SUCCESS;

  event = nullptr;

  constexpr size_t max_packet_size  = 1024 * 1024;  // 1MB
  constexpr size_t read_buffer_size = 4096;
  std::string      sql_buffer;
  sql_buffer.reserve(8192);

  bool msg_end  = false;
  bool oversized = false;

  while (!msg_end) {
    char read_buffer[read_buffer_size];
    int  read_len = ::read(fd_, read_buffer, read_buffer_size);
    if (read_len < 0) {
      if (errno == EAGAIN) {
        continue;
      }
      LOG_ERROR("Failed to read socket of %s, %s", addr(), strerror(errno));
      return RC::IOERR_READ;
    }
    if (read_len == 0) {
      LOG_INFO("The peer has been closed %s", addr());
      return RC::IOERR_CLOSE;
    }

    int chunk_len = read_len;
    for (int i = 0; i < read_len; i++) {
      if (read_buffer[i] == 0) {
        chunk_len = i;
        msg_end   = true;
        break;
      }
    }

    if (!oversized) {
      if (sql_buffer.size() + chunk_len > max_packet_size) {
        oversized = true;
      } else {
        sql_buffer.append(read_buffer, chunk_len);
      }
    }

    // 如果这一轮读到了'\0'，那么即使后面还有数据也直接丢弃
    if (msg_end) {
      break;
    }
  }

  if (oversized) {
    LOG_WARN("The length of sql exceeds the limitation %zu", max_packet_size);
    return RC::IOERR_TOO_LONG;
  }

  LOG_INFO("receive command(size=%zu): %s", sql_buffer.size(), sql_buffer.c_str());
  event = new SessionEvent(this);
  event->set_query(sql_buffer);
  return rc;
}

RC PlainCommunicator::write_state(SessionEvent *event, bool &need_disconnect)
{
  SqlResult    *sql_result   = event->sql_result();
  const int     buf_size     = 2048;
  char         *buf          = new char[buf_size];
  const string &state_string = sql_result->state_string();
  if (state_string.empty()) {
    const char *result = RC::SUCCESS == sql_result->return_code() ? "SUCCESS" : "FAILURE";
    snprintf(buf, buf_size, "%s\n", result);
  } else {
    snprintf(buf, buf_size, "%s > %s\n", strrc(sql_result->return_code()), state_string.c_str());
  }

  RC rc = writer_->writen(buf, strlen(buf));
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to send data to client. err=%s", strerror(errno));
    need_disconnect = true;
    delete[] buf;
    return RC::IOERR_WRITE;
  }

  need_disconnect = false;
  delete[] buf;

  return RC::SUCCESS;
}

RC PlainCommunicator::write_debug(SessionEvent *request, bool &need_disconnect)
{
  if (!session_->sql_debug_on()) {
    return RC::SUCCESS;
  }

  SqlDebug &sql_debug = request->sql_debug();

  const list<string> &debug_infos = sql_debug.get_debug_infos();
  for (auto &debug_info : debug_infos) {
    RC rc = writer_->writen(debug_message_prefix_.data(), debug_message_prefix_.size());
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to send data to client. err=%s", strerror(errno));
      need_disconnect = true;
      return RC::IOERR_WRITE;
    }

    rc = writer_->writen(debug_info.data(), debug_info.size());
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to send data to client. err=%s", strerror(errno));
      need_disconnect = true;
      return RC::IOERR_WRITE;
    }

    char newline = '\n';

    rc = writer_->writen(&newline, 1);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to send new line to client. err=%s", strerror(errno));
      need_disconnect = true;
      return RC::IOERR_WRITE;
    }
  }

  need_disconnect = false;
  return RC::SUCCESS;
}

RC PlainCommunicator::write_result(SessionEvent *event, bool &need_disconnect)
{
  RC rc = write_result_internal(event, need_disconnect);
  if (!need_disconnect) {
    RC rc1 = write_debug(event, need_disconnect);
    if (OB_FAIL(rc1)) {
      LOG_WARN("failed to send debug info to client. rc=%s, err=%s", strrc(rc), strerror(errno));
    }
  }
  if (!need_disconnect) {
    rc = writer_->writen(send_message_delimiter_.data(), send_message_delimiter_.size());
    if (OB_FAIL(rc)) {
      LOG_ERROR("Failed to send data back to client. ret=%s, error=%s", strrc(rc), strerror(errno));
      need_disconnect = true;
      return rc;
    }
  }
  writer_->flush();  // TODO handle error
  return rc;
}

RC PlainCommunicator::write_result_internal(SessionEvent *event, bool &need_disconnect)
{
  RC rc = RC::SUCCESS;

  need_disconnect = true;

  SqlResult *sql_result = event->sql_result();

  if (RC::SUCCESS != sql_result->return_code() || !sql_result->has_operator()) {
    return write_state(event, need_disconnect);
  }

  rc = sql_result->open();
  if (OB_FAIL(rc)) {
    sql_result->close();
    sql_result->set_return_code(rc);
    return write_state(event, need_disconnect);
  }

  const TupleSchema &schema   = sql_result->tuple_schema();
  const int          cell_num = schema.cell_num();

  string header_line;
  if (cell_num > 0) {
    for (int i = 0; i < cell_num; i++) {
      const TupleCellSpec &spec  = schema.cell_at(i);
      const char          *alias = spec.alias();
      if (alias != nullptr && alias[0] != 0) {
        if (i != 0) {
          header_line.append(" | ");
        }
        header_line.append(alias);
      }
    }
    header_line.push_back('\n');
  }
  bool header_written = false;

  bool has_output = false;
  rc = RC::SUCCESS;
  if (event->session()->get_execution_mode() == ExecutionMode::CHUNK_ITERATOR
      && event->session()->used_chunk_mode()) {
    rc = write_chunk_result(sql_result, has_output, header_line, header_written);
  } else {
    rc = write_tuple_result(sql_result, has_output, header_line, header_written);
  }

  if (OB_FAIL(rc)) {
    if (sql_result->has_operator()) {
      sql_result->close();
    }
    sql_result->set_return_code(rc);
    return write_state(event, need_disconnect);
  }

  need_disconnect = false;

  RC rc_close = sql_result->close();
  if (OB_SUCC(rc)) {
    rc = rc_close;
  }

  if (OB_FAIL(rc)) {
    sql_result->set_return_code(rc);
    return write_state(event, need_disconnect);
  }

  if (!header_written && !header_line.empty()) {
    rc = writer_->writen(header_line.data(), header_line.size());
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to send data to client. err=%s", strerror(errno));
      sql_result->set_return_code(rc);
      return write_state(event, need_disconnect);
    }
    header_written = true;
  }

  // 成功返回查询结果后，确保当前语句的状态被置为 SUCCESS，
  // 避免沿用上一条语句的失败状态而导致客户端误判。
  sql_result->set_return_code(RC::SUCCESS);
  sql_result->set_state_string("");

  if (schema.cell_num() == 0 && !has_output) {
    return write_state(event, need_disconnect);
  }

  return RC::SUCCESS;
}

RC PlainCommunicator::write_tuple_result(
    SqlResult *sql_result, bool &has_output, const std::string &header_line, bool &header_written)
{
  RC rc = RC::SUCCESS;
  Tuple *tuple = nullptr;
  has_output = false;
  auto write_header_if_needed = [&]() -> RC {
    if (!header_written && !header_line.empty()) {
      RC header_rc = writer_->writen(header_line.data(), header_line.size());
      if (OB_FAIL(header_rc)) {
        LOG_WARN("failed to send header to client. err=%s", strerror(errno));
        sql_result->close();
        return header_rc;
      }
      header_written = true;
    }
    return RC::SUCCESS;
  };

  while (RC::SUCCESS == (rc = sql_result->next_tuple(tuple))) {
    assert(tuple != nullptr);

    rc = write_header_if_needed();
    if (OB_FAIL(rc)) {
      return rc;
    }

    has_output = true;
    int cell_num = tuple->cell_num();
    for (int i = 0; i < cell_num; i++) {
      if (i != 0) {
        const char *delim = " | ";

        rc = writer_->writen(delim, strlen(delim));
        if (OB_FAIL(rc)) {
          LOG_WARN("failed to send data to client. err=%s", strerror(errno));
          sql_result->close();
          return rc;
        }
      }

      Value value;
      rc = tuple->cell_at(i, value);
      if (rc != RC::SUCCESS) {
        LOG_WARN("failed to get tuple cell value. rc=%s", strrc(rc));
        sql_result->close();
        return rc;
      }

      string cell_str = value.to_string();

      rc = writer_->writen(cell_str.data(), cell_str.size());
      if (OB_FAIL(rc)) {
        LOG_WARN("failed to send data to client. err=%s", strerror(errno));
        sql_result->close();
        return rc;
      }
    }

    char newline = '\n';

    rc = writer_->writen(&newline, 1);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to send data to client. err=%s", strerror(errno));
      sql_result->close();
      return rc;
    }
  }

  if (rc == RC::RECORD_EOF) {
    rc = RC::SUCCESS;
  }

  if (OB_SUCC(rc)) {
    rc = write_header_if_needed();
  }
  return rc;
}

RC PlainCommunicator::write_chunk_result(
    SqlResult *sql_result, bool &has_output, const std::string &header_line, bool &header_written)
{
  RC rc = RC::SUCCESS;
  Chunk chunk;
  has_output = false;
  auto write_header_if_needed = [&]() -> RC {
    if (!header_written && !header_line.empty()) {
      RC header_rc = writer_->writen(header_line.data(), header_line.size());
      if (OB_FAIL(header_rc)) {
        LOG_WARN("failed to send header to client. err=%s", strerror(errno));
        sql_result->close();
        return header_rc;
      }
      header_written = true;
    }
    return RC::SUCCESS;
  };

  while (RC::SUCCESS == (rc = sql_result->next_chunk(chunk))) {
    rc = write_header_if_needed();
    if (OB_FAIL(rc)) {
      return rc;
    }

    if (!has_output && chunk.rows() > 0) {
      has_output = true;
    }
    int col_num = chunk.column_num();
    for (int row_idx = 0; row_idx < chunk.rows(); row_idx++) {
      for (int col_idx = 0; col_idx < col_num; col_idx++) {
        if (col_idx != 0) {
          const char *delim = " | ";

          rc = writer_->writen(delim, strlen(delim));
          if (OB_FAIL(rc)) {
            LOG_WARN("failed to send data to client. err=%s", strerror(errno));
            sql_result->close();
            return rc;
          }
        }

        Value value = chunk.get_value(col_idx, row_idx);

        string cell_str = value.to_string();

        rc = writer_->writen(cell_str.data(), cell_str.size());
        if (OB_FAIL(rc)) {
          LOG_WARN("failed to send data to client. err=%s", strerror(errno));
          sql_result->close();
          return rc;
        }
      }
      char newline = '\n';

      rc = writer_->writen(&newline, 1);
      if (OB_FAIL(rc)) {
        LOG_WARN("failed to send data to client. err=%s", strerror(errno));
        sql_result->close();
        return rc;
      }
    }
    chunk.reset();
  }

  if (rc == RC::RECORD_EOF) {
    rc = RC::SUCCESS;
  }

  if (OB_SUCC(rc)) {
    rc = write_header_if_needed();
  }

  return rc;
}
